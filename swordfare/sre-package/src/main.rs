use std::env;
use std::error::Error;
use std::fs::{self, DirBuilder, File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, ExitCode, ExitStatus, Stdio};

fn write_plan(preflight: &Path, archive: &Path) -> Result<ExitStatus> {
    // Canonicalize so Command never searches PATH for a launcher. This must
    // be a trusted host parser explicitly chosen by the developer.
    let preflight = trusted_executable(preflight)?;
    let package = sre_package::stage_kiwi_zip(archive)?;
    let [library] = package.guest_libraries.as_slice() else {
        return Err("preview requires exactly one selected ARM64 library".into());
    };
    let status = clean_command(&preflight)
        .arg("--write-plugin-plan")
        .arg(package.path().join(library))
        .status()?;
    // Own the stage through the child wait; never expose it after this call.
    drop(package);
    Ok(status)
}

type Result<T> = std::result::Result<T, Box<dyn Error + Send + Sync>>;
const PLUGIN_DIR_ENV: &str = "SWORDF_DEV_PLUGIN_DIR";
const MAX_PLUGIN_SLOTS: usize = 8;
const PLUGIN_PLAN_ENV: &str = "SWORDF_DEV_PLUGIN_PLAN";
const ASSETS_ENV: &str = "SWORDF_DEV_SELECTED_ASSETS";
const MAX_PLAN: u64 = 128 << 20;

fn trusted_executable(path: &Path) -> Result<PathBuf> {
    let path = path.canonicalize()?;
    if !path.is_file() {
        return Err("expected an explicitly supplied trusted executable file".into());
    }
    Ok(path)
}

fn clean_command(path: &Path) -> Command {
    let mut command = Command::new(path);
    command.env_remove(PLUGIN_PLAN_ENV).env_remove(PLUGIN_DIR_ENV).env_remove(ASSETS_ENV)
        .env_remove("SWORDF_DEV_GLOBAL_ASSETS")
        .env_remove("SWORDF_SHARED_DOCUMENTS").env_remove("SWORDF_SHARED_RESOURCES")
        .env_remove("SWORDF_SESSION_STOP_FILE").env_remove("SWORDF_DISPLAY_CONTROL")
        .env_remove("SWORDF_RCSP_EVENTS");
    command
}

fn capture_plan(preflight: &Path, mode: &str, input: &Path, slot: Option<usize>, file: &mut File, limit: u64) -> Result<u64> {
    let mut command = clean_command(preflight);
    command.arg(mode).arg(input).stdin(Stdio::null()).stdout(Stdio::piped());
    if let Some(slot) = slot {
        command.arg(slot.to_string());
    }
    let mut child = command.spawn()?;
    let copy = io::copy(&mut child.stdout.take().unwrap().take(limit + 1), file);
    if !matches!(&copy, Ok(bytes) if *bytes <= limit) {
        let _ = child.kill();
        let _ = child.wait();
        return Err("could not capture bounded preflight plan".into());
    }
    let status = child.wait()?;
    if !status.success() {
        return Err(format!("preflight {mode} failed: {status}").into());
    }
    let bytes = copy?;
    if bytes == 0 {
        return Err(format!("preflight {mode} emitted no plan").into());
    }
    file.seek(SeekFrom::Start(0))?;
    Ok(bytes)
}

fn private_dir_builder() -> DirBuilder {
    let mut builder = DirBuilder::new();
    #[cfg(unix)]
    {
        use std::os::unix::fs::DirBuilderExt;
        builder.mode(0o700);
    }
    builder
}

fn fresh_state(path: &Path, id: &str) -> Result<PathBuf> {
    if path.file_name().is_none() {
        return Err("FRESH_STATE must name a dedicated directory".into());
    }
    match fs::symlink_metadata(path) {
        Ok(metadata) => {
            if !metadata.is_dir() || metadata.file_type().is_symlink() {
                return Err("FRESH_STATE must be an empty, private, non-symlink directory".into());
            }
            #[cfg(unix)]
            {
                use std::os::unix::fs::PermissionsExt;
                if metadata.permissions().mode() & 0o077 != 0 {
                    return Err("existing FRESH_STATE must be private (chmod 700)".into());
                }
            }
            if fs::read_dir(path)?.next().is_some() {
                return Err("FRESH_STATE must be empty; existing game profiles are not accepted".into());
            }
        }
        Err(err) if err.kind() == io::ErrorKind::NotFound => private_dir_builder().create(path)?,
        Err(err) => return Err(err.into()),
    }

    let path = path.canonicalize()?;
    let mut marker = OpenOptions::new().write(true).create_new(true)
        .open(path.join(".sre-kiwi-mod"))?;
    writeln!(marker, "{id}")?;
    private_dir_builder().create(path.join("files"))?;
    private_dir_builder().create(path.join("cache"))?;
    Ok(path)
}

fn run_kiwi(
    mode: &str, preflight: &Path, runner: &Path, archive: &Path, stock_engine: &Path,
    assets: &Path, state: &Path,
) -> Result<ExitStatus> {
    let preflight = trusted_executable(preflight)?;
    let runner = trusted_executable(runner)?;
    let assets = assets.canonicalize()?;
    if !assets.is_dir() {
        return Err("STOCK_ASSETS must be a directory".into());
    }
    let state_name = state.file_name().ok_or("FRESH_STATE must name a dedicated directory")?;
    let state_parent = state.parent().filter(|p| !p.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new(".")).canonicalize()?;
    let state = state_parent.join(state_name);
    if state.starts_with(&assets) {
        return Err("FRESH_STATE must not be inside STOCK_ASSETS".into());
    }
    let stock_engine = stock_engine.canonicalize()?;
    if !stock_engine.is_file() {
        return Err("Stock engine must be a regular input file".into());
    }
    let package = sre_package::stage_kiwi_zip(archive)?;
    if package.guest_libraries.len() > MAX_PLUGIN_SLOTS {
        return Err("preview supports at most eight selected ARM64 libraries".into());
    }
    let plan_dir = if package.guest_libraries.is_empty() {
        None
    } else {
        let directory = tempfile::Builder::new().prefix("sre-guest-plans-").tempdir()?;
        let mut manifest = OpenOptions::new().write(true).create_new(true)
            .open(directory.path().join("slots.tsv"))?;
        let mut remaining = MAX_PLAN;
        for (slot, library) in package.guest_libraries.iter().enumerate() {
            let mut plan = OpenOptions::new().write(true).create_new(true)
                .open(directory.path().join(format!("{slot}.plan")))?;
            remaining -= capture_plan(&preflight, "--write-plugin-plan", &package.path().join(library),
                Some(slot), &mut plan, remaining)?;
            writeln!(manifest, "{slot}\t{}", library.display())?;
        }
        Some(directory)
    };
    let mut stock_plan = tempfile::tempfile()?;
    capture_plan(&preflight, "--write-runner-plan", &stock_engine, None, &mut stock_plan, MAX_PLAN)?;
    let state = fresh_state(&state, &package.id)?;
    let mut command = clean_command(&runner);
    command.arg(mode).arg(&assets).arg(state).stdin(Stdio::from(stock_plan))
        .env(ASSETS_ENV, package.path());
    // Same read-only resource root as Waygate; the selected ZIP still
    // gets a separately staged override root and dedicated writable state.
    if assets.join("menu.scene").is_file() {
        command.env("SWORDF_SHARED_RESOURCES", "1");
    }
    if let Some(directory) = &plan_dir {
        command.env(PLUGIN_DIR_ENV, directory.path());
        if package.guest_libraries.len() == 1 {
            command.env(PLUGIN_PLAN_ENV, directory.path().join("0.plan"));
        }
    }
    let status = command.status()?;
    drop(plan_dir);
    drop(package);
    Ok(status)
}

fn report(result: Result<ExitStatus>) -> ExitCode {
    match result {
        Ok(status) if status.success() => ExitCode::SUCCESS,
        Ok(status) => status.code().filter(|code| (1..=255).contains(code))
            .map_or(ExitCode::FAILURE, |code| ExitCode::from(code as u8)),
        Err(err) => {
            eprintln!("sre-package: {err}");
            ExitCode::FAILURE
        }
    }
}

fn main() -> ExitCode {
    let args: Vec<_> = env::args_os().skip(1).collect();
    match args.as_slice() {
        [mode, preflight, archive] if mode == "--write-plugin-plan" =>
            report(write_plan(Path::new(preflight), Path::new(archive))),
        [mode, preflight, runner, archive, stock_engine, assets, state]
            if mode == "--run-kiwi" || mode == "--smoke-kiwi" =>
        {
            let runner_mode = if mode == "--smoke-kiwi" { "--menu-smoke" } else { "--play" };
            report(run_kiwi(runner_mode, Path::new(preflight), Path::new(runner), Path::new(archive),
                Path::new(stock_engine), Path::new(assets), Path::new(state)))
        }
        _ => {
            eprintln!("usage: sre-package --write-plugin-plan PREFLIGHT KIWI_ZIP");
            eprintln!("       sre-package --run-kiwi|--smoke-kiwi PREFLIGHT RUNNER ZIP STOCK_ELF_OR_APK STOCK_ASSETS FRESH_STATE");
            ExitCode::from(2)
        }
    }
}
