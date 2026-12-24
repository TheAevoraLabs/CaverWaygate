// SPDX-License-Identifier: GPL-3.0-only
//! Original Android runtime adapter for the Waygate Legacy engine profile.
use crate::library::{LaunchOutcome, LaunchStatus, Result, SessionCommand};
use serde::{Deserialize, Serialize};
use std::{
    ffi::OsString,
    fs,
    io::{self, BufRead, BufReader, Read, Write},
    path::{Path, PathBuf},
    process::{Command, Stdio},
};

fn sidecar(directory: &Path, name: &str) -> Result<PathBuf> {
    let executable = directory.join(format!("{name}{}", std::env::consts::EXE_SUFFIX));
    if !executable.is_file() {
        return Err(format!("Missing Swordfare sidecar: {}", executable.display()).into());
    }
    Ok(executable)
}

#[cfg(feature = "legacy-swordfare")]
pub(crate) const WORKER_SWITCH: &str = swordfare_preflight::WORKER_SWITCH;
#[cfg(not(feature = "legacy-swordfare"))]
pub(crate) const WORKER_SWITCH: &str = "--internal-swordfare-preflight";

pub(crate) const fn available() -> bool {
    cfg!(all(feature = "legacy-swordfare", target_os = "linux"))
}

#[cfg(not(feature = "legacy-swordfare"))]
pub(crate) fn unavailable_message() -> &'static str {
    "This Waygate build does not include Swordfare Legacy. Choose Nightly or Light."
}
#[cfg(feature = "legacy-swordfare")]
pub(crate) fn unavailable_message() -> &'static str {
    "Swordfare Legacy is currently supported on Linux only. Choose Nightly or Light."
}

#[cfg(feature = "legacy-swordfare")]
fn preflight_worker() -> Result<Command> {
    let mut worker = crate::library::engine_command(&std::env::current_exe()?);
    worker.arg(WORKER_SWITCH).stdin(Stdio::null());
    Ok(worker)
}

#[cfg(not(feature = "legacy-swordfare"))]
fn preflight_worker() -> Result<Command> {
    Err(unavailable_message().into())
}

pub(crate) fn install_stock_engine(input: &Path, destination: &Path) -> Result<()> {
    if !available() { return Err(unavailable_message().into()); }
    let parent = destination.parent().ok_or("Missing Legacy engine directory")?;
    fs::create_dir_all(parent)?;
    let pending = parent.join(format!(".engine-{}-{}.tmp", std::process::id(), crate::library::stamp()));
    let output = fs::OpenOptions::new().write(true).create_new(true).open(&pending)?;
    let result = (|| -> Result<()> {
        let run = preflight_worker()?.arg("--extract-stock-engine").arg(input)
            .stdout(output).output()?;
        if !run.status.success() {
            return Err(format!("Unsupported Legacy engine: {}",
                String::from_utf8_lossy(&run.stderr).trim()).into());
        }
        fs::rename(&pending, destination)?;
        Ok(())
    })();
    if result.is_err() { let _ = fs::remove_file(pending); }
    result
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum Resolution {
    #[default]
    Auto,
    Compact,
    Default,
    Sharp,
}

impl Resolution {
    fn window_size(self) -> &'static str {
        match self {
            Self::Auto => "auto",
            Self::Compact => "640x360",
            Self::Default => "960x540",
            Self::Sharp => "1280x720",
        }
    }
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub(crate) enum Presentation {
    #[default]
    Windowed,
    Fullscreen,
}
impl Presentation {
    fn token(self) -> &'static str {
        match self { Self::Windowed => "windowed", Self::Fullscreen => "fullscreen" }
    }
}
#[derive(Clone, Debug, Serialize, Deserialize)]
pub(crate) struct Profile {
    pub(crate) package: PathBuf,
    pub(crate) assets: PathBuf,
    #[serde(default)]
    pub(crate) resolution: Resolution,
    #[serde(default)]
    pub(crate) presentation: Presentation,
    #[serde(default)]
    pub(crate) edge_smoothing: bool,
}

pub(crate) fn validated_profile(package: PathBuf, assets: PathBuf) -> Result<Profile> {
    if !package.is_file() || !assets.join("resources/menu.scene").is_file() {
        return Err("Select a stock Android package and an APK-style staged asset directory".into());
    }
    Ok(Profile { package: package.canonicalize()?, assets: assets.canonicalize()?, resolution: Resolution::default(), presentation: Presentation::default(), edge_smoothing: false })
}

pub(crate) fn launch(switch: &str, mut args: impl Iterator<Item = OsString>) -> Result<()> {
    const USAGE: &str = "Expected: waygate --swordfare <stock package> <staged assets root> <Swordfare state directory>";
    let package = PathBuf::from(args.next().ok_or(USAGE)?);
    let assets = PathBuf::from(args.next().ok_or(USAGE)?);
    let state = PathBuf::from(args.next().ok_or(USAGE)?);
    if args.next().is_some() { return Err(USAGE.into()); }
    let profile = validated_profile(package, assets)?;
    let (_keep_open, control) = std::sync::mpsc::channel();
    let experimental = matches!(switch, "--swordfare-experimental" | "--swordfare-experimental-smoke");
    if experimental && !profile.package.extension().is_some_and(|e| e == "so") {
        return Err("Experimental guest mode requires a local ARM64 .so".into());
    }
    launch_profile(&profile, &state, None, &InstanceMods::default(), |event| {
        if let LaunchStatus::Message(text) = event { println!("{text}"); }
    }, control, matches!(switch, "--swordfare-smoke" | "--swordfare-experimental-smoke"), experimental)?;
    Ok(())
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct LegacyCapabilities {
    engine: String,
    version: String,
    architecture: String,
    renderer: String,
    window_presets: bool,
    shared_saves: bool,
    mods: bool,
}
#[derive(Clone, Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct DisplayRequest {
    pub(crate) fullscreen: bool,
    pub(crate) resolution: Resolution,
    pub(crate) pixel_width: u32,
    pub(crate) pixel_height: u32,
}
enum LegacyEvent {
    Display(DisplayRequest),
    DisplayError,
    Hello,
    Capabilities(LegacyCapabilities),
    Ready,
    Closed,
}
impl LegacyEvent {
    fn parse(line: &[u8]) -> Option<Self> {
        let text = std::str::from_utf8(line).ok()?.trim_end_matches(['\r', '\n']);
        match text.strip_prefix("RCSP/1 ")? {
            "hello" => Some(Self::Hello),
            "ready" => Some(Self::Ready),
            "closed" => Some(Self::Closed),
            "display-error" => Some(Self::DisplayError),
            other if other.len() <= 2048 => {
                if let Some(payload) = other.strip_prefix("display-settings ") {
                    let request: DisplayRequest = serde_json::from_str(payload).ok()?;
                    if request.pixel_width == 0 || request.pixel_height == 0
                        || request.pixel_width > 32768 || request.pixel_height > 32768 { return None; }
                    Some(Self::Display(request))
                } else {
                    serde_json::from_str(other.strip_prefix("capabilities ")?)
                        .ok().map(Self::Capabilities)
                }
            },
            _ => None,
        }
    }
}
#[derive(Default)]
struct Handshake {
    hello: bool,
    accepted: bool,
    ready: bool,
    closed: bool,
    require_mods: bool,
}
impl Handshake {
    fn observe(&mut self, event: LegacyEvent) -> Result<Option<LaunchStatus>> {
        match event {
            LegacyEvent::Hello if !self.hello => self.hello = true,
            LegacyEvent::Capabilities(c) if self.hello && !self.accepted => {
                if c.engine != "legacy" || c.version != "1.4.13" || c.architecture != "aarch64"
                    || c.renderer != "gles1" || !c.window_presets || !c.shared_saves || (self.require_mods && !c.mods) {
                    return Err("Legacy runner advertised an incompatible capability set".into());
                }
                self.accepted = true;
            }
            LegacyEvent::Ready if self.accepted && !self.ready => {
                self.ready = true;
                return Ok(Some(LaunchStatus::Message("Legacy ready · Swordigo 1.4.13 · fixed-function GL".into())));
            }
            LegacyEvent::Display(request) if self.ready && !self.closed => {
                return Ok(Some(LaunchStatus::LegacyDisplay(request)));
            }
            LegacyEvent::DisplayError if self.ready && !self.closed => {
                return Ok(Some(LaunchStatus::Message("Legacy could not apply that display mode; see the Log tab".into())));
            }
            LegacyEvent::Closed if self.ready && !self.closed => self.closed = true,
            _ => return Err("Legacy runner reported an invalid RCSP/1 lifecycle sequence".into()),
        }
        Ok(None)
    }
}

const MAX_LEGACY_LIBRARIES: usize = 8;
const MAX_LEGACY_ASSET_ROOTS: usize = 32;
const MAX_LEGACY_PACKAGES: usize = 128;
const MAX_LEGACY_PLAN_BYTES: u64 = 256 << 20;

#[derive(Default)]
pub(crate) struct InstanceMods {
    asset_roots: Vec<PathBuf>,
    package_roots: Vec<PathBuf>,
    libraries: Vec<PathBuf>,
}

struct InstancePlans(PathBuf);
impl Drop for InstancePlans {
    fn drop(&mut self) { let _ = fs::remove_dir_all(&self.0); }
}

impl InstanceMods {
    #[cfg(test)]
    pub(crate) fn asset_roots(&self) -> &[PathBuf] { &self.asset_roots }
    #[cfg(test)]
    pub(crate) fn package_roots(&self) -> &[PathBuf] { &self.package_roots }

    pub(crate) fn add_installed(&mut self, directory: &Path, desktop_native: bool) -> Result<()> {
        let fail = |reason: &str| format!("Legacy mod {}: {reason}", directory.display());
        let libraries = directory.join("libraries");
        let arm64 = libraries.join("arm64-v8a");
        let mut native = Vec::new();
        for path in [&libraries, &arm64] {
            if let Ok(meta) = fs::symlink_metadata(path)
                && (!meta.is_dir() || meta.file_type().is_symlink()) {
                return Err(fail("invalid libraries directory").into());
            }
        }
        let selected = if arm64.is_dir() { &arm64 } else { &libraries };
        if selected.is_dir() {
            for item in fs::read_dir(selected)? {
                let item = item?;
                let name = item.file_name();
                let Some(name) = name.to_str() else { return Err(fail("invalid library filename").into()); };
                if name.starts_with('.') || !name.ends_with(".so") ||
                    matches!(name, "libGlossHook.so" | "libProHook.so") { continue; }
                if !item.file_type()?.is_file() { return Err(fail("native library must be a regular file").into()); }
                let mut header = [0u8; 20];
                fs::File::open(item.path())?.read_exact(&mut header)?;
                if &header[..7] != b"\x7fELF\x02\x01\x01" || header[16..20] != [3, 0, 183, 0] {
                    return Err(fail("native library is not Android ARM64 ELF").into());
                }
                native.push(item.path());
            }
        }
        native.sort();
        if native.is_empty() && (desktop_native ||
            (libraries.is_dir() && fs::read_dir(&libraries)?.next().is_some())) {
            return Err(fail("no loadable Android ARM64 library; use the matching backend or disable this mod").into());
        }
        if self.libraries.len() + native.len() > MAX_LEGACY_LIBRARIES {
            return Err("Legacy supports at most eight enabled ARM64 mod libraries".into());
        }
        let mut assets = false;
        for name in ["resources", "music"] {
            match fs::symlink_metadata(directory.join(name)) {
                Ok(meta) if meta.is_dir() && !meta.file_type().is_symlink() => assets = true,
                Ok(_) => return Err(fail("music and resources must be regular directories").into()),
                Err(error) if error.kind() == io::ErrorKind::NotFound => {}
                Err(error) => return Err(error.into()),
            }
        }
        if assets {
            if self.asset_roots.len() == MAX_LEGACY_ASSET_ROOTS {
                return Err("Legacy supports at most 32 enabled mod asset roots".into());
            }
            self.asset_roots.push(directory.to_owned());
        } else if native.is_empty() {
            return Err(fail("no Kiwi resources, music, or ARM64 libraries; use ReCaver or disable this mod").into());
        }
        if self.package_roots.len() >= MAX_LEGACY_PACKAGES { return Err("Too many installed Legacy packages".into()); }
        self.package_roots.push(directory.to_owned());
        self.libraries.extend(native);
        Ok(())
    }

    fn prepare(&self, state: &Path) -> Result<Option<InstancePlans>> {
        if self.asset_roots.is_empty() && self.libraries.is_empty() { return Ok(None); }
        let path = state.join(format!(".instance-mods-{}-{}", std::process::id(), crate::library::stamp()));
        let mut builder = fs::DirBuilder::new();
        #[cfg(unix)]
        {
            use std::os::unix::fs::DirBuilderExt;
            builder.mode(0o700);
        }
        builder.create(&path)?;
        let plans = InstancePlans(path);
        let mut remaining = MAX_LEGACY_PLAN_BYTES;
        for (slot, library) in self.libraries.iter().enumerate() {
            let mut output = fs::OpenOptions::new().create_new(true).write(true)
                .open(plans.0.join(format!("{slot}.plan")))?;
            let mut child = preflight_worker()?.arg("--write-plugin-plan")
                .arg(library).arg(slot.to_string())
                .stdout(Stdio::piped()).spawn()?;
            let copied = match child.stdout.take() {
                Some(pipe) => io::copy(&mut pipe.take(remaining + 1), &mut output),
                None => Err(io::Error::other("missing native plan pipe")),
            };
            if !matches!(&copied, Ok(n) if *n <= remaining) {
                let _ = child.kill();
                let _ = child.wait();
                return Err("Legacy could not write the bounded mod plan".into());
            }
            let size = copied?;
            if !child.wait()?.success() || size == 0 {
                return Err(format!("Legacy could not prepare {}", library.display()).into());
            }
            remaining -= size;
        }
        Ok(Some(plans))
    }
}

pub(crate) fn launch_registered(
    profile: &Profile, state: &Path, shared_saves: Option<&Path>, mods: &InstanceMods, status: impl FnMut(LaunchStatus),
    control: std::sync::mpsc::Receiver<SessionCommand>, smoke: bool,
) -> Result<LaunchOutcome> {
    launch_profile(profile, state, shared_saves, mods, status, control, smoke, false)
}

fn launch_profile(
    profile: &Profile, state: &Path, shared_saves: Option<&Path>, mods: &InstanceMods, mut status: impl FnMut(LaunchStatus),
    control: std::sync::mpsc::Receiver<SessionCommand>, smoke: bool, experimental: bool,
) -> Result<LaunchOutcome> {
    if !available() {
        return Err(unavailable_message().into());
    }
    let package = &profile.package;
    let assets = &profile.assets;
    let menu = if shared_saves.is_some() { assets.join("menu.scene") } else { assets.join("resources/menu.scene") };
    if !package.is_file() || (shared_saves.is_some() && !package.extension().is_some_and(|e| e == "so")) {
        return Err("Legacy needs the verified stock ARM64 engine library".into());
    }
    if !menu.is_file() { return Err("Import the shared Swordigo game assets into Waygate first".into()); }
    let here = std::env::current_exe()?;
    let directory = here.parent().ok_or("No Waygate executable directory")?;
    let runner = match crate::swordfare_runner::resolve(directory)? {
        Some(verified) => verified, None => sidecar(directory, "swordfare-runner")?,
    };
    let marker_name = if experimental { ".swordfare-experimental-v1" } else { ".swordfare-profile-v1" };
    if state.exists() {
        let marker = state.join(marker_name);
        if state.is_symlink() || !state.is_dir() || marker.is_symlink() || !marker.is_file() {
            return Err("Existing state directory is not a dedicated profile for this Swordfare mode".into());
        }
    } else {
        fs::create_dir(&state)?;
        fs::write(state.join(marker_name), b"Swordfare profile v1\n")?;
    }
    for name in ["files", "cache"] {
        let path = state.join(name);
        if !path.exists() {
            fs::create_dir(&path)?;
        }
        if path.is_symlink() || !path.is_dir() {
            return Err(format!("Invalid Swordfare profile subdirectory: {name}").into());
        }
    }

    let profile_lock = fs::OpenOptions::new().create(true).truncate(false).write(true)
        .open(state.join(".running.lock"))?;
    profile_lock.try_lock().map_err(|_| "This Swordfare profile is already running")?;
    let stop_file = state.join(format!(".request-stop-{}-{}", std::process::id(), crate::library::stamp()));
    struct StopFile(PathBuf);
    impl Drop for StopFile {
        fn drop(&mut self) { let _ = fs::remove_file(&self.0); }
    }
    let stop_file = StopFile(stop_file);
    let display_file = StopFile(stop_file.0.with_extension("display"));
    let display_pending = StopFile(stop_file.0.with_extension("display-next"));
    let _display_claimed = StopFile(stop_file.0.with_extension("display-active"));
    let mode = if experimental {
        if smoke { "--experimental-smoke" } else { "--experimental-play" }
    } else if smoke && shared_saves.is_some() { "--menu-smoke" }
        else if smoke { "--abi-smoke" } else { "--play" };
    let mut command = Command::new(runner);
    command.arg(mode).arg(assets).arg(state)
        .env("SWORDF_SESSION_STOP_FILE", &stop_file.0)
        .env("SWORDF_WINDOW_SIZE", profile.resolution.window_size())
        .env("SWORDF_WINDOW_MODE", profile.presentation.token())
        .env("SWORDF_EDGE_SAMPLES", if profile.edge_smoothing { "4" } else { "0" })
        .env_remove("SWORDF_SHARED_RESOURCES")
        .env_remove("SWORDF_SHARED_DOCUMENTS")
        .env_remove("SWORDF_RCSP_EVENTS").env_remove("SWORDF_DISPLAY_CONTROL");
    if experimental {
        command.env_remove("SWORDF_DEV_PLUGIN_DIR").env_remove("SWORDF_DEV_PLUGIN_PLAN")
            .env_remove("SWORDF_DEV_GLOBAL_ASSETS").env_remove("SWORDF_DEV_SELECTED_ASSETS");
    }
    let instance_plans = mods.prepare(state)?;
    if let Some(plans) = &instance_plans {
        command.arg("--instance-mods").arg(&plans.0);
        if mods.package_roots.is_empty() { command.args(&mods.asset_roots); }
    }
    if !mods.package_roots.is_empty() {
        let instance = state.parent().ok_or("Missing instance directory")?.canonicalize()?;
        let writable = instance.join("kiwi-data");
        let create_private_dir = |path: &Path| -> Result<()> {
            let mut builder = fs::DirBuilder::new();
            #[cfg(unix)]
            {
                use std::os::unix::fs::DirBuilderExt;
                builder.mode(0o700);
            }
            match builder.create(path) {
                Ok(()) => {}
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists => {}
                Err(e) => return Err(e.into()),
            }
            if path.is_symlink() || !path.is_dir() || path.canonicalize()? != path {
                return Err(format!("Invalid Legacy mod data directory: {}", path.display()).into());
            }
            Ok(())
        };
        create_private_dir(&writable)?;
        for package in &mods.package_roots {
            let id = package.file_name().ok_or("Missing Legacy mod ID")?;
            let data = writable.join(id);
            create_private_dir(&data)?;
            create_private_dir(&data.join("data"))?;
            create_private_dir(&data.join("saves"))?;
        }
        command.arg("--kiwi-mounts").arg(&writable).args(&mods.package_roots);
    }
    let mut log = None;
    if let Some(saves) = shared_saves {
        let log_path = state.parent().ok_or("Missing instance directory")?.join("engine.log");
        // Bind only the known save root. A registered instance never inherits
        // developer guest plugin plans or overlays from its shell.
        command.env("SWORDF_SHARED_DOCUMENTS", saves)
            .env("SWORDF_SHARED_RESOURCES", "1")
            .env("SWORDF_RCSP_EVENTS", "1")
            .env("SWORDF_DISPLAY_CONTROL", &display_file.0)
            .env_remove("SWORDF_DEV_PLUGIN_DIR").env_remove("SWORDF_DEV_PLUGIN_PLAN")
            .env_remove("SWORDF_DEV_GLOBAL_ASSETS").env_remove("SWORDF_DEV_SELECTED_ASSETS")
            .env_remove("SWORDF_SMOKE_TOUCHES").env_remove("SWORDF_SMOKE_KEYS").env_remove("SWORDF_SMOKE_FRAMES")
            .env_remove("SWORDF_SMOKE_FRAME").env_remove("SWORDF_TEST_MOD_INIT_RESULT");
        let output = fs::File::create(log_path)?;
        command.stdout(Stdio::piped()).stderr(output.try_clone()?);
        log = Some(output);
    }
    let mut loader = preflight_worker()?
        .arg(if experimental { "--write-experimental-plan" } else { "--write-runner-plan" })
        .arg(&package)
        .stdout(Stdio::piped())
        .spawn()?;
    let input = loader.stdout.take().ok_or("No loader pipe")?;
    let launched = command.stdin(Stdio::from(input)).spawn();
    let mut game = match launched {
        Ok(game) => game,
        Err(err) => { let _ = loader.kill(); let _ = loader.wait(); return Err(err.into()); }
    };
    status(LaunchStatus::Message(if experimental {
        "Starting experimental Legacy guest · non-stock ARM64"
    } else { "Starting Legacy · original ARM64" }.into()));
    let (notify, notices) = std::sync::mpsc::channel();
    let reader = game.stdout.take().zip(log).map(|(pipe, mut log)| {
        std::thread::spawn(move || {
            let mut lines = BufReader::new(pipe);
            let mut line = Vec::new();
            while let Ok(n) = lines.read_until(b'\n', &mut line) {
                if n == 0 { break; }
                let _ = log.write_all(&line);
                if let Some(event) = LegacyEvent::parse(&line) { let _ = notify.send(event); }
                line.clear();
            }
        })
    });
    let mut loaded_status = None;
    let mut handshake = Handshake { require_mods: instance_plans.is_some(), ..Default::default() };
    let readiness_deadline = std::time::Instant::now() + std::time::Duration::from_secs(45);
    let result = (|| -> Result<_> {
        let mut stop_at = None;
        loop {
            for event in notices.try_iter() {
                if let Some(message) = handshake.observe(event)? {
                    status(message);
                }
            }
            if shared_saves.is_some() && !handshake.ready
                && std::time::Instant::now() > readiness_deadline {
                return Err("Legacy did not report readiness; see the instance log".into());
            }
            if loaded_status.is_none() {
                loaded_status=loader.try_wait()?;
            }
            if let Some(exit) = game.try_wait()? { return Ok((exit, stop_at.is_some())); }
            match control.recv_timeout(std::time::Duration::from_millis(60)) {
                Ok(SessionCommand::Stop) if stop_at.is_none() => {
                    fs::File::create_new(&stop_file.0)?;
                    stop_at = Some(std::time::Instant::now());
                }
                Ok(SessionCommand::LegacyDisplay { fullscreen, resolution })
                    if handshake.ready && !smoke && shared_saves.is_some() && stop_at.is_none() => {
                    let mode = if fullscreen { "fullscreen" } else { "windowed" };
                    let data = format!("{mode} {}\n", resolution.window_size());
                    if let Err(e) = fs::write(&display_pending.0, data)
                        .and_then(|_| fs::rename(&display_pending.0, &display_file.0))
                    {
                        status(LaunchStatus::Message(format!("Could not send Legacy display settings: {e}")));
                    }
                }
                _ => {}
            }
            if stop_at.is_some_and(|time| time.elapsed() > std::time::Duration::from_secs(15)) {
                return Err("Swordfare did not shut down after the stop request".into());
            }
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
    })();
    if result.is_err() { let _ = game.kill(); let _ = game.wait(); let _ = loader.kill(); }
    if let Some(reader) = reader { let _ = reader.join(); }
    let loaded = match loaded_status { Some(status) => status, None => loader.wait()?, };
    let (game, stopped) = result?;
    if !loaded.success() || !game.success() {
        return Err(format!("Legacy session failed (loader {loaded}, runner {game}); see the instance log").into());
    }
    for event in notices.try_iter() {
        if let Some(message) = handshake.observe(event)? {
            status(message);
        }
    }
    if shared_saves.is_some() && (!handshake.ready || !handshake.closed) {
        return Err("Legacy exited without completing the RCSP/1 lifecycle".into());
    }
    Ok(if stopped { LaunchOutcome::Cancelled } else { LaunchOutcome::Closed })
}


#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn legacy_requires_a_negotiated_lifecycle() -> Result<()> {
        let mut handshake = Handshake::default();
        assert!(handshake.observe(LegacyEvent::Ready).is_err());
        let caps = br#"RCSP/1 capabilities {"engine":"legacy","version":"1.4.13","architecture":"aarch64","renderer":"gles1","windowPresets":true,"sharedSaves":true,"mods":false}"#;
        assert!(LegacyEvent::parse(b"game says RCSP/1 ready").is_none());
        handshake.observe(LegacyEvent::Hello)?;
        handshake.observe(LegacyEvent::parse(caps).unwrap())?;
        assert!(handshake.observe(LegacyEvent::Ready)?.is_some());
        let report = br#"RCSP/1 display-settings {"fullscreen":true,"resolution":"auto","pixelWidth":3000,"pixelHeight":1876}"#;
        assert!(matches!(handshake.observe(LegacyEvent::parse(report).unwrap())?,
            Some(LaunchStatus::LegacyDisplay(DisplayRequest { fullscreen: true, pixel_width: 3000, .. }))));
        handshake.observe(LegacyEvent::Closed)?;
        assert!(handshake.closed);
        Ok(())
    }
}
