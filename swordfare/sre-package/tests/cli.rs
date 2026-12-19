#![cfg(unix)]

use std::fs;
use std::io::Write;
use std::os::unix::fs::PermissionsExt;
use std::path::Path;
use std::process::{Command, Output};
use zip::{write::SimpleFileOptions, ZipWriter};

fn fixture(path: &Path, libraries: usize) {
    let mut elf = [0; 120];
    elf[..7].copy_from_slice(b"\x7fELF\x02\x01\x01");
    for (index, value) in [(16, 3), (18, 183), (20, 1), (32, 64), (52, 64), (54, 56),
        (56, 1), (64, 1), (96, 120), (104, 120)]
    {
        elf[index] = value;
    }
    let mut zip = ZipWriter::new(fs::File::create(path).unwrap());
    let opts = SimpleFileOptions::default();
    zip.start_file("properties.toml", opts).unwrap();
    zip.write_all(b"[mod]\nid='synthetic'\n").unwrap();
    zip.start_file("resources/fixture.txt", opts).unwrap();
    zip.write_all(b"asset").unwrap();
    for i in 0..libraries {
        zip.start_file(format!("libraries/arm64-v8a/lib{i}.so"), opts).unwrap();
        zip.write_all(&elf).unwrap();
    }
    zip.finish().unwrap();
}

#[test]
fn keeps_stage_alive_only_through_preflight_and_forwards_status() {
    let t = tempfile::tempdir().unwrap();
    let archive = t.path().join("selected.zip");
    let parser = t.path().join("trusted-parser");
    fs::write(&parser, r#"#!/bin/sh
test "$1" = "--write-plugin-plan" || exit 81
test -f "$2" || exit 82
test "$(cat "$(dirname "$2")/../../resources/fixture.txt")" = asset || exit 83
printf '%s\n' "$2"
exit 42
"#).unwrap();
    fs::set_permissions(&parser, fs::Permissions::from_mode(0o700)).unwrap();
    let run = || -> Output {
        Command::new(env!("CARGO_BIN_EXE_sre-package"))
            .arg("--write-plugin-plan").arg(&parser).arg(&archive)
            .output().unwrap()
    };
    fixture(&archive, 1);
    let result = run();
    assert_eq!(result.status.code(), Some(42));
    let stdout = String::from_utf8(result.stdout).unwrap();
    let staged = Path::new(stdout.trim());
    assert!(staged.ends_with("libraries/arm64-v8a/lib0.so"));
    assert!(!staged.ancestors().nth(3).unwrap().exists());

    for count in [0, 2] {
        fixture(&archive, count);
        let result = run();
        assert_eq!(result.status.code(), Some(1));
        assert!(result.stdout.is_empty());
        assert!(String::from_utf8(result.stderr).unwrap().contains("exactly one"));
    }
}

#[test]
fn hands_off_checked_plans_and_isolates_state_and_assets() {
    let t = tempfile::tempdir().unwrap();
    let archive = t.path().join("selected.zip");
    let parser = t.path().join("trusted-parser");
    let runner = t.path().join("trusted-runner");
    let apk = t.path().join("stock.apk");
    let assets = t.path().join("assets");
    fs::write(&apk, b"fake APK input").unwrap();
    fs::create_dir(&assets).unwrap();
    fs::write(assets.join("menu.scene"),b"direct Waygate resource root").unwrap();
    let executable = |path: &Path, script| {
        fs::write(path, script).unwrap();
        fs::set_permissions(path, fs::Permissions::from_mode(0o700)).unwrap();
    };
    executable(&parser, r#"#!/bin/sh
test -z "$SWORDF_DEV_PLUGIN_PLAN$SWORDF_DEV_PLUGIN_DIR$SWORDF_DEV_SELECTED_ASSETS$SWORDF_SHARED_DOCUMENTS$SWORDF_SHARED_RESOURCES$SWORDF_DEV_GLOBAL_ASSETS$SWORDF_DISPLAY_CONTROL" || exit 71
test -f "$2" || exit 72
case "$1" in
--write-plugin-plan) printf 'plugin-plan %s %s\n' "$3" "${2##*/}";;
--write-runner-plan) printf 'stock-plan\n';;
*) exit 73;;
esac
"#);
    executable(&runner, r#"#!/bin/sh
test "$(cat)" = stock-plan || exit 74
test -z "$SWORDF_SHARED_DOCUMENTS$SWORDF_DEV_GLOBAL_ASSETS$SWORDF_DISPLAY_CONTROL$SWORDF_SESSION_STOP_FILE$SWORDF_RCSP_EVENTS" || exit 89
test "$SWORDF_SHARED_RESOURCES" = 1 || exit 90
test -d "$2" && test -d "$3/files" && test -d "$3/cache" || exit 75
test "$(cat "$3/.sre-kiwi-mod")" = synthetic || exit 76
test "$(cat "$SWORDF_DEV_SELECTED_ASSETS/resources/fixture.txt")" = asset || exit 77
if [ "$1" = "--play" ]; then
    test -d "$SWORDF_DEV_PLUGIN_DIR" || exit 78
    test "$(cat "$SWORDF_DEV_PLUGIN_DIR/0.plan")" = "plugin-plan 0 lib0.so" || exit 84
    if [ -f "$SWORDF_DEV_PLUGIN_DIR/1.plan" ]; then
        test -z "$SWORDF_DEV_PLUGIN_PLAN" || exit 85
        test "$(cat "$SWORDF_DEV_PLUGIN_DIR/1.plan")" = "plugin-plan 1 lib1.so" || exit 86
    else
        test "$SWORDF_DEV_PLUGIN_PLAN" = "$SWORDF_DEV_PLUGIN_DIR/0.plan" || exit 87
    fi
    grep -q 'libraries/arm64-v8a/lib0.so' "$SWORDF_DEV_PLUGIN_DIR/slots.tsv" || exit 88
elif [ "$1" = "--menu-smoke" ]; then
    test -z "$SWORDF_DEV_PLUGIN_PLAN$SWORDF_DEV_PLUGIN_DIR" || exit 79
else
    exit 80
fi
printf '%s\n%s\n%s\n' "$SWORDF_DEV_SELECTED_ASSETS" "$SWORDF_DEV_PLUGIN_PLAN" "$SWORDF_DEV_PLUGIN_DIR"
"#);

    let run = |mode, state: &Path| {
        Command::new(env!("CARGO_BIN_EXE_sre-package"))
            .args([mode]).arg(&parser).arg(&runner).arg(&archive).arg(&apk).arg(&assets).arg(state)
            .env("SWORDF_DEV_PLUGIN_PLAN", "must-not-leak")
            .env("SWORDF_DEV_PLUGIN_DIR", "must-not-leak")
            .env("SWORDF_DEV_SELECTED_ASSETS", "must-not-leak")
            .env("SWORDF_DEV_GLOBAL_ASSETS", "must-not-leak")
            .env("SWORDF_SHARED_DOCUMENTS", "must-not-leak")
            .env("SWORDF_SHARED_RESOURCES", "must-not-leak")
            .env("SWORDF_DISPLAY_CONTROL", "must-not-leak")
            .env("SWORDF_SESSION_STOP_FILE", "must-not-leak")
            .env("SWORDF_RCSP_EVENTS", "must-not-leak")
            .output().unwrap()
    };
    for (mode, count) in [("--run-kiwi", 1), ("--run-kiwi", 2), ("--smoke-kiwi", 0)] {
        fixture(&archive, count);
        let state = t.path().join(format!("state-{count}"));
        let result = run(mode, &state);
        assert!(result.status.success(), "{result:?}");
        let stdout = String::from_utf8(result.stdout).unwrap();
        for path in stdout.lines().filter(|s| !s.is_empty()) {
            assert!(!Path::new(path).exists(), "temp path still exists");
        }
        assert_eq!(fs::read_to_string(state.join(".sre-kiwi-mod")).unwrap(), "synthetic\n");
        assert!(!run(mode, &state).status.success());
    }

    fixture(&archive, 9);
    let excess = t.path().join("state-excess");
    let result = run("--run-kiwi", &excess);
    assert!(!result.status.success() && !excess.exists());
    assert!(String::from_utf8(result.stderr).unwrap().contains("at most eight"));

    fixture(&archive, 1);
    // A failing parser's partial stdout must not reach the runner.
    executable(&parser, "#!/bin/sh\nprintf 'partial'\nexit 91\n");
    let state = t.path().join("state-failed");
    let result = run("--run-kiwi", &state);
    assert!(!result.status.success());
    assert!(result.stdout.is_empty() && !state.exists());
}
