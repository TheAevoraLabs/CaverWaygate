// SPDX-License-Identifier: GPL-3.0-only

fn main() {
    use std::{env, fs};
    for path in [
        "release-build",
        "src",
        "Cargo.lock",
        "Cargo.toml",
        "build.rs",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    println!("cargo:rerun-if-env-changed=WAYGATE_VERIFY_NO_RESERVE");
    let verification = env::var_os("WAYGATE_VERIFY_NO_RESERVE").is_some();
    let absolute = if verification {
        assert!(matches!(env::var("WAYGATE_DISTRIBUTION").as_deref(), Err(_) | Ok("local")));
        0 // Unreserved local verification only; not a release identity.
    } else {
        let lock = fs::File::options()
            .create(true)
            .append(true)
            .open(".waygate-build.lock")
            .unwrap();
        lock.lock().unwrap();
        let previous = match fs::read_to_string(".waygate-build") {
            Ok(n) => n
                .trim()
                .parse::<u64>()
                .expect("Invalid Waygate build counter"),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => 0,
            Err(e) => panic!("{e}"),
        };
        let absolute = previous.checked_add(1).unwrap();
        fs::write(".waygate-build.tmp", absolute.to_string()).unwrap();
        fs::rename(".waygate-build.tmp", ".waygate-build").unwrap();
        absolute
    };
    let release = fs::read_to_string("release-build")
        .unwrap()
        .trim()
        .parse::<u64>()
        .unwrap();
    println!("cargo:rerun-if-env-changed=WAYGATE_DISTRIBUTION");
    println!("cargo:rerun-if-env-changed=WAYGATE_BUNDLED_SWORDF");
    println!("cargo:rustc-check-cfg=cfg(waygate_bundled_swordfare)");
    let distribution = env::var("WAYGATE_DISTRIBUTION").unwrap_or_else(|_| "local".into());
    assert!(matches!(distribution.as_str(), "local" | "stable" | "beta"));
    let linux_legacy = env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux")
        && env::var_os("CARGO_FEATURE_LEGACY_SWORDFARE").is_some();
    if linux_legacy {
        if let Some(path) = env::var_os("WAYGATE_BUNDLED_SWORDF") {
            let path = fs::canonicalize(path).expect("qualified Swordfare runner");
            let bytes = fs::read(&path).expect("read qualified Swordfare runner");
            assert!(bytes.len() >= 64 && bytes.len() <= 32 * 1024 * 1024
                && bytes[..6] == *b"\x7fELF\x02\x01" && bytes[18..20] == *b">\0",
                "Swordfare runner must be a bounded x86_64 ELF");
            println!("cargo:rerun-if-changed={}", path.display());
            println!("cargo:rustc-env=WAYGATE_BUNDLED_SWORDF={}", path.display());
            println!("cargo:rustc-cfg=waygate_bundled_swordfare");
        } else {
            assert_eq!(distribution, "local",
                "Official Linux Legacy builds require the exact qualified WAYGATE_BUNDLED_SWORDF");
        }
    }
    println!("cargo:rustc-env=WAYGATE_BUILD={release}");
    println!("cargo:rustc-env=WAYGATE_ABSOLUTE={absolute}");
    println!("cargo:rustc-env=WAYGATE_DISTRIBUTION={distribution}");
    println!(
        "cargo:rustc-env=WAYGATE_TARGET={}",
        env::var("TARGET").unwrap()
    );
    println!("cargo:rerun-if-changed=assets/waygate-icon.ico");
    println!("cargo:rerun-if-changed=assets/waygate.rc");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        embed_resource::compile_for("assets/waygate.rc", ["waygate"], embed_resource::NONE)
            .manifest_required()
            .expect("embed the Waygate application icon");
    }
}
