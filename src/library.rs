// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

use crate::engine_settings::{self, Change, LaunchOptions, NativeSettings, Renderer};
use serde::{Deserialize, Serialize};
use std::{
    env, fs,
    io::{self, Read, Write},
    path::{Path, PathBuf},
    process::{Command, Stdio},
};
pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;
#[derive(Debug, Deserialize)]
pub(crate) struct NativeModWarning {
    pub host: String,
    pub mods: Vec<ForeignMod>,
}
#[derive(Debug, Deserialize)]
pub(crate) struct ForeignMod {
    pub id: String,
    pub name: String,
    pub targets: Vec<String>,
    #[serde(rename = "continue")]
    pub action: ForeignModAction,
}
#[derive(Debug, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub(crate) enum ForeignModAction {
    SkipMod,
    SkipNative,
}
pub(crate) enum LaunchStatus {
    Message(String),
    NativeWarning(NativeModWarning),
    EngineWarning(String),
    EngineTrustWarning(String),
    SecurityPolicy(crate::security_policy::SessionPolicy),
    LegacyDisplay(crate::swordfare::DisplayRequest),
}
pub(crate) enum SessionCommand {
    Stop,
    Continue,
    TrustEngineExact,
    LegacySaveRiskAccepted,
    LegacySmokeTrustInstalledMods,
    LegacyDisplay { fullscreen: bool, resolution: crate::swordfare::Resolution },
}
#[derive(Debug, PartialEq)]
pub(crate) enum LaunchOutcome {
    Closed,
    Detached,
    Cancelled,
}

fn parse_native_warning(payload: &str) -> Result<NativeModWarning> {
    let warning: NativeModWarning = serde_json::from_str(payload)?;
    if warning.host.is_empty()
        || warning.mods.is_empty()
        || warning
            .mods
            .iter()
            .any(|m| m.id.is_empty() || m.targets.is_empty())
    {
        return Err("Incomplete native compatibility warning".into());
    }
    Ok(warning)
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub(crate) enum EngineProfile {
    #[default]
    Nightly,
    Light,
    Legacy,
}
impl EngineProfile {
    pub(crate) const ALL: [Self; 3] = [Self::Nightly, Self::Light, Self::Legacy];
    pub(crate) fn label(self) -> &'static str {
        match self {
            Self::Nightly => "ReCaver Nightly",
            Self::Light => "ReCaver Light",
            Self::Legacy => "Legacy",
        }
    }
    pub(crate) fn uses_recaver_settings(self) -> bool { self != Self::Legacy }
}
#[derive(Serialize, Deserialize, Clone, Default)]
pub struct Profile {
    pub title: String,
    pub mods: Vec<PathBuf>,
    pub light: bool,
    // Ordinal storage was implicit in older libraries. Once a profile is
    // archived, surviving profiles keep their original directories.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    storage_slot: Option<usize>,
    #[serde(default)]
    pub disabled: Vec<usize>,
    #[serde(default)]
    pub launch_options: LaunchOptions,
    #[serde(default)]
    pub description: String,
    #[serde(default)]
    pub version: String,
    #[serde(default)]
    pub source: String,
    #[serde(default)]
    pub mod_id: String,
    #[serde(default)]
    pub artwork: Option<PathBuf>,
    #[serde(default)]
    pub blocked: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub swordfare: Option<crate::swordfare::Profile>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) engine_profile: Option<EngineProfile>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) legacy_resolution: Option<crate::swordfare::Resolution>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) legacy_presentation: Option<crate::swordfare::Presentation>,
    #[serde(default)]
    pub(crate) legacy_edge_smoothing: bool,
}
impl Profile {
    pub(crate) fn engine_profile(&self) -> EngineProfile {
        self.engine_profile.unwrap_or_else(|| {
            if self.swordfare.is_some() { EngineProfile::Legacy }
            else if self.light { EngineProfile::Light }
            else { EngineProfile::Nightly }
        })
    }
    pub(crate) fn legacy_resolution(&self) -> crate::swordfare::Resolution {
        self.legacy_resolution.or_else(|| self.swordfare.as_ref().map(|p| p.resolution))
            .unwrap_or_default()
    }
    pub(crate) fn legacy_presentation(&self) -> crate::swordfare::Presentation {
        self.legacy_presentation.or_else(|| self.swordfare.as_ref().map(|p| p.presentation))
            .unwrap_or_default()
    }
    pub(crate) fn choose_engine(&mut self, engine: EngineProfile) {
        self.engine_profile = Some(engine);
        if engine.uses_recaver_settings() {
            self.light = engine == EngineProfile::Light;
        }
    }
    pub fn blocked_reason(&self) -> Option<&str> {
        // Old builds cached a platform failure at import. The selected engine now
        // checks compatibility at launch; never discard unrelated saved errors.
        self.blocked.as_deref().filter(|reason| {
            !reason.starts_with("Unsupported native library for ")
                && !reason.starts_with("Incompatible native library for ")
        })
    }
}
#[derive(Serialize, Deserialize, Clone, Default)]
pub struct Library {
    #[serde(skip)]
    pub(crate) saved_registration: Option<Vec<u8>>,
    pub profiles: Vec<Profile>,
    pub selected: usize,
    pub assets: PathBuf,
    pub engines: [PathBuf; 2],
    #[serde(default)]
    pub runtimes: crate::engines::Engines,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) legacy_source: Option<crate::swordfare::Profile>,
    #[serde(default)]
    pub beta: bool,
    #[serde(default, alias = "performance")]
    pub solid_panels: bool,
    #[serde(default)]
    pub reduce_motion: bool,
    #[serde(skip)]
    pub root: PathBuf,
    #[serde(skip)]
    pub catalog: Vec<crate::store::Listing>,
    #[serde(skip)]
    pub feed_status: String,
}
#[derive(Deserialize, Default)]
struct Metadata {
    #[serde(alias = "title")]
    name: Option<String>,
    #[serde(alias = "modId")]
    id: Option<String>,
    #[serde(default, deserialize_with = "string_version")]
    version: String,
    #[serde(default, alias = "desc")]
    description: String,
}
#[derive(Deserialize, Default)]
struct Entry {
    #[serde(alias = "library")]
    native: Option<PathBuf>,
}
#[derive(Deserialize, Default)]
struct Manifest {
    #[serde(rename = "mod", default)]
    meta: Metadata,
    #[serde(default)]
    entry: Entry,
    #[serde(flatten)]
    root: Metadata,
}
fn string_version<'de, D: serde::Deserializer<'de>>(d: D) -> std::result::Result<String, D::Error> {
    let v = serde_json::Value::deserialize(d)?;
    Ok(v.as_str()
        .map(str::to_owned)
        .unwrap_or_else(|| v.to_string()))
}
fn has_manifest(p: &Path) -> bool {
    ["mod.toml", "properties.toml", "mod.json", "info.json"]
        .iter()
        .any(|name| p.join(name).is_file())
}
fn package_dirs(root: &Path) -> Result<Vec<PathBuf>> {
    let mut dirs = vec![];
    if has_manifest(root) {
        dirs.push(root.to_owned());
    }
    if root.join("mods").is_dir() {
        for entry in fs::read_dir(root.join("mods"))? {
            let entry = entry?;
            if entry.file_type()?.is_dir() && has_manifest(&entry.path()) {
                dirs.push(entry.path())
            }
        }
    }
    dirs.sort();
    Ok(dirs)
}
struct Stage(PathBuf);
impl Drop for Stage {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
fn manifest(dir: &Path) -> Result<Manifest> {
    for file in ["mod.toml", "properties.toml"] {
        let path = dir.join(file);
        if path.is_file() {
            return Ok(toml::from_str(&fs::read_to_string(path)?)?);
        }
    }
    for name in ["mod.json", "info.json"] {
        let f = dir.join(name);
        if f.is_file() {
            return Ok(Manifest {
                meta: serde_json::from_slice(&fs::read(f)?)?,
                ..Default::default()
            });
        }
    }
    Ok(Manifest::default())
}
fn checked_mod_manifest(dir: &Path, ids: &mut std::collections::HashSet<String>) -> Result<Manifest> {
    if dir.join("classes.dex").exists() {
        return Err("Android package requires a desktop port".into());
    }
    let m = manifest(dir)?;
    if let Some(id) = m.meta.id.as_ref().or(m.root.id.as_ref()) {
        if !ids.insert(id.clone()) {
            return Err(format!("Duplicate mod ID: {id}").into());
        }
    }
    Ok(m)
}

fn validate_mod(
    dir: &Path, ids: &mut std::collections::HashSet<String>, engine_validates_native: bool,
) -> Result<()> {
    let m = checked_mod_manifest(dir, ids)?;
    if let Some(relative) = m.entry.native {
        let root = dir.canonicalize()?;
        let relative = Path::new(&relative);
        if !relative.components().any(|part| matches!(part, std::path::Component::Normal(_)))
            || relative.components().any(|part| matches!(part,
                std::path::Component::Prefix(_) | std::path::Component::RootDir |
                std::path::Component::ParentDir))
        {
            return Err("Native entry outside mod directory".into());
        }
        let requested = root.join(relative);
        let path = match requested.canonicalize() {
            Ok(path) => path,
            Err(error) if engine_validates_native && error.kind() == io::ErrorKind::NotFound => {
                // The newer engine owns missing-vs-foreign classification and
                // the user decision. Still reject a dangling/escaping symlink
                // in the path before delegating to it.
                for ancestor in requested.ancestors() {
                    match fs::symlink_metadata(ancestor) {
                        Ok(_) => {
                            if !ancestor.canonicalize()?.starts_with(&root) {
                                return Err("Native entry outside mod directory".into());
                            }
                            break;
                        }
                        Err(missing) if missing.kind() == io::ErrorKind::NotFound => {}
                        Err(other) => return Err(other.into()),
                    }
                }
                return Ok(());
            }
            Err(error) => return Err(error.into()),
        };
        if !path.starts_with(&root) {
            return Err("Native entry outside mod directory".into());
        }
        if engine_validates_native {
            return Ok(());
        }
        if path.extension() != Some(std::ffi::OsStr::new(env::consts::DLL_EXTENSION)) {
            return Err(format!(
                "Unsupported native library for {}: {}",
                env::consts::OS,
                path.display()
            )
            .into());
        }
        #[cfg(target_os = "linux")]
        {
            let mut header = [0u8; 20];
            fs::File::open(&path)?.read_exact(&mut header)?;
            let machine = u16::from_le_bytes([header[18], header[19]]);
            if &header[..4] != b"\x7fELF"
                || header[4]
                    != if cfg!(target_pointer_width = "64") {
                        2
                    } else {
                        1
                    }
                || matches!((env::consts::ARCH,machine),("x86_64",m) if m!=62)
                || (cfg!(target_arch = "aarch64") && machine != 183)
            {
                return Err(format!(
                    "Incompatible native library for {}: {}",
                    env::consts::ARCH,
                    path.display()
                )
                .into());
            }
        }
    }
    Ok(())
}
/// Resolve the selected profile in launcher order. The Android resolver
/// only sees installed packages, never environment-selected plugin paths.
fn legacy_instance_mods(profile: &Profile, instance: &Path) -> Result<crate::swordfare::InstanceMods> {
    let mut result = crate::swordfare::InstanceMods::default();
    if profile.mods.iter().enumerate().all(|(i, _)| profile.disabled.contains(&i)) {
        return Ok(result);
    }
    let installed = instance.join("mods");
    let canonical_installed = installed.canonicalize()?;
    if installed.is_symlink() || canonical_installed.parent() != Some(instance.canonicalize()?.as_path()) {
        return Err("Invalid Waygate instance mods directory".into());
    }
    let mut ids = std::collections::HashSet::new();
    for (index, path) in profile.mods.iter().enumerate() {
        if profile.disabled.contains(&index) { continue; }
        let dir = path.canonicalize()?;
        if path.is_symlink() || !dir.is_dir() || dir.parent() != Some(&canonical_installed) || !has_manifest(&dir) {
            return Err(format!("Legacy mod is not installed in this instance: {}", path.display()).into());
        }
        let manifest = checked_mod_manifest(&dir, &mut ids)?;
        // The root native entry belongs to ReCaver. Legacy validates only
        // the chosen Android ABI, which may be the only native build shipped.
        let installed_id = dir.file_name().and_then(|name| name.to_str());
        if installed_id.is_none() || installed_id != manifest.meta.id.as_deref().or(manifest.root.id.as_deref()) {
            return Err(format!("Legacy mod directory does not match its declared ID: {}", dir.display()).into());
        }
        result.add_installed(&dir, manifest.entry.native.is_some())?;
    }
    Ok(result)
}
fn copy_dir(src: &Path, dst: &Path) -> Result<()> {
    fs::create_dir(dst)?;
    for e in fs::read_dir(src)? {
        let e = e?;
        let target = dst.join(e.file_name());
        if e.file_type()?.is_dir() {
            copy_dir(&e.path(), &target)?;
        } else if e.file_type()?.is_file() {
            fs::copy(e.path(), target)?;
        } else {
            return Err("Unsupported link in directory".into());
        }
    }
    Ok(())
}
// Only merge into a newly staged copy. Existing progress wins collisions.
fn overlay_progress(src: &Path, dst: &Path) -> Result<()> {
    if !src.exists() {
        return Ok(());
    }
    if src.is_symlink() {
        return Err("Linked save directories cannot be migrated".into());
    }
    fs::create_dir_all(dst)?;
    for item in fs::read_dir(src)? {
        let item = item?;
        let target = dst.join(item.file_name());
        if item.file_type()?.is_dir() {
            overlay_progress(&item.path(), &target)?
        } else if item.file_type()?.is_file() {
            fs::copy(item.path(), target)?;
        } else {
            return Err("Linked save files cannot be migrated".into());
        }
    }
    Ok(())
}
fn resources(p: &Path) -> Option<PathBuf> {
    [p.join("assets/resources"), p.join("resources")]
        .into_iter()
        .find(|d| d.is_dir())
        .or_else(|| {
            (p.join("menu.scene").is_file() || p.join("gamedata.gdata").is_file())
                .then(|| p.to_owned())
        })
}
fn unpack(file: &Path, dst: &Path) -> Result<()> {
    let mut archive = crate::zip_guard::open(fs::File::open(file)?,50000)?;
    let mut remaining = 4u64 << 30;
    if archive.len() > 100000 {
        return Err("Too many files".into());
    }
    fs::create_dir(dst)?;
    for i in 0..archive.len() {
        let entry = archive.by_index(i)?;
        crate::assets::safe_path(entry.name())?;
        let name = entry.enclosed_name().ok_or("Unsafe archive path")?;
        if entry.is_symlink() {
            return Err("Archive contains links".into());
        }
        if entry.is_dir() {
            continue;
        }
        let path = dst.join(name);
        fs::create_dir_all(path.parent().unwrap())?;
        let mut f = fs::File::create_new(path)?;
        let expected=entry.size();
        if expected>remaining {return Err("Archive exceeds 4 GiB".into())}
        let n = io::copy(&mut entry.take(expected + 1), &mut f)?;
        if n!=expected {return Err("Inconsistent ZIP entry length".into())}
        remaining = remaining.checked_sub(n).ok_or("Archive exceeds 4 GiB")?;
    }
    Ok(())
}
pub(crate) fn engine_command(exe: &Path) -> Command {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        let mut command = Command::new(exe);
        // CREATE_NO_WINDOW keeps the console engine's inherited RCSP pipes.
        command.creation_flags(0x08000000);
        command
    }
    #[cfg(not(windows))]
    Command::new(exe)
}

fn read_registration(path: &Path) -> io::Result<Option<Vec<u8>>> {
    match fs::read(path) {
        Ok(bytes) => Ok(Some(bytes)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e),
    }
}

impl Library {
    pub(crate) fn registration_current(&self) -> Result<bool> {
        Ok(read_registration(&self.root.join("library.json"))? == self.saved_registration)
    }

    pub fn open() -> Result<Self> {
        let dirs = directories::ProjectDirs::from("org", "Aevora", "CaverWaygate")
            .ok_or("No home directory")?;
        let root = dirs.data_local_dir().to_owned();
        fs::create_dir_all(&root)?;
        let file = root.join("library.json");
        let registration = read_registration(&file)?;
        let mut lib: Self = if let Some(bytes) = &registration {
            let data: serde_json::Value = serde_json::from_slice(bytes)?;
            let legacy = data.get("runtimes").is_none();
            let mut saved: Self = serde_json::from_value(data)?;
            if legacy && saved.engines.iter().any(|e| !e.as_os_str().is_empty()) {
                saved.runtimes.external = true;
            }
            saved
        } else {
            Self {
                profiles: vec![Profile {
                    title: "Swordigo".into(),
                    ..Default::default()
                }],
                ..Default::default()
            }
        };
        lib.root = root;
        lib.saved_registration = registration;
        if lib.selected >= lib.profiles.len() {
            return Err("Invalid profile index".into());
        }
        let mut slots = std::collections::HashSet::new();
        if !(0..lib.profiles.len()).all(|index| slots.insert(lib.profile_slot(index))) {
            return Err("Profile storage directories must be unique".into());
        }
        let mut roots = vec![
            env::current_exe()?.parent().unwrap().to_owned(),
            dirs.data_local_dir().parent().unwrap().join("recaver"),
        ];
        if let Some(dir) = env::var_os("RECAVER_HOME") {
            roots.insert(0, dir.into())
        }
        for dir in roots {
            if lib.assets.as_os_str().is_empty() {
                if let Some(a) = resources(&dir) {
                    lib.assets = a.canonicalize()?
                }
            }
        }
        lib.initialize_installation_folders()?;
        // Preserve missing registrations for explicit recovery and diagnosis.
        // Earlier builds kept an archive. Migrate it opportunistically
        // during library setup, never pass it to a Legacy game session.
        if lib.legacy_engine().is_none()
            && let Some(old_source) = lib.legacy_source.as_ref().into_iter()
                .chain(lib.profiles.iter().filter_map(|p| p.swordfare.as_ref()))
                .find(|p| p.package.is_file())
        {
            let _ = lib.import_legacy_stock(&old_source.package);
        }
        Ok(lib)
    }
    /// Register stock inputs once; changing them never creates an instance.
    pub(crate) fn register_swordfare(&mut self, registration: crate::swordfare::Profile) -> Result<()> {
        let old = self.legacy_source.replace(registration);
        if let Err(error) = self.save() {
            self.legacy_source = old;
            return Err(error);
        }
        Ok(())
    }
    pub(crate) fn legacy_engine_path(&self) -> PathBuf {
        self.root.join("legacy-engine/libswordigo.so")
    }
    pub(crate) fn legacy_engine(&self) -> Option<PathBuf> {
        let managed = self.legacy_engine_path();
        if managed.is_file() { return Some(managed); }
        self.legacy_source.as_ref().into_iter()
            .chain(self.profiles.iter().filter_map(|p| p.swordfare.as_ref()))
            .find(|input| input.package.extension().is_some_and(|e| e == "so") && input.package.is_file())
            .map(|input| input.package.clone())
    }
    pub(crate) fn set_swordfare_resolution(&mut self, resolution: crate::swordfare::Resolution) -> Result<()> {
        let index = self.selected;
        if self.profile().engine_profile() != EngineProfile::Legacy {
            return Err("Launch resolution only applies to Legacy".into());
        }
        let old = self.profiles[index].legacy_resolution.replace(resolution);
        if let Err(error) = self.save() {
            self.profiles[index].legacy_resolution = old;
            return Err(error);
        }
        Ok(())
    }
    pub(crate) fn set_legacy_presentation(&mut self, mode: crate::swordfare::Presentation) -> Result<()> {
        let index = self.selected;
        if self.profile().engine_profile() != EngineProfile::Legacy {
            return Err("This display mode only applies to Legacy".into());
        }
        let previous = self.profiles[index].legacy_presentation.replace(mode);
        if let Err(error) = self.save() {
            self.profiles[index].legacy_presentation = previous;
            return Err(error);
        }
        Ok(())
    }
    pub(crate) fn set_legacy_edge_smoothing(&mut self, enabled: bool) -> Result<()> {
        let index = self.selected;
        if self.profile().engine_profile() != EngineProfile::Legacy {
            return Err("This edge smoothing setting only applies to Legacy".into());
        }
        let previous = std::mem::replace(&mut self.profiles[index].legacy_edge_smoothing, enabled);
        if let Err(error) = self.save() {
            self.profiles[index].legacy_edge_smoothing = previous;
            return Err(error);
        }
        Ok(())
    }
    fn library_lock(&self) -> Result<fs::File> {
        let lock = fs::File::options().create(true).truncate(false).write(true)
            .open(self.root.join("library.lock"))?;
        for _ in 0..100 {
            match lock.try_lock() {
                Ok(())=>return Ok(lock),
                Err(fs::TryLockError::WouldBlock)=>std::thread::sleep(std::time::Duration::from_millis(10)),
                Err(fs::TryLockError::Error(e))=>return Err(e.into()),
            }
        }
        lock.try_lock().map_err(|_| "Another Waygate operation is saving. Retry in a moment.")?;
        Ok(lock)
    }

    pub(crate) fn activate_assets(&mut self, path: PathBuf) -> Result<()> {
        let _lock = self.library_lock()?;
        let mut next = self.clone();
        let current = read_registration(&self.root.join("library.json"))?;
        if current != self.saved_registration {
            // Rebase only this single field. In particular, do not undo an
            // engine registration completed during a long extraction.
            let bytes = current.as_deref().ok_or("Library was removed during import")?;
            let mut latest: Self = serde_json::from_slice(bytes)?;
            let previous: PathBuf = match &self.saved_registration {
                Some(old) => serde_json::from_slice::<Self>(old)?.assets,
                None => PathBuf::new(),
            };
            if latest.assets != previous || latest.selected >= latest.profiles.len() {
                return Err("Active assets or profiles changed during import. Reopen Waygate and retry.".into());
            }
            latest.root = self.root.clone();
            latest.catalog = self.catalog.clone();
            latest.feed_status = self.feed_status.clone();
            next = latest;
        }
        next.assets = path;
        next.write_locked()?;
        *self = next;
        Ok(())
    }

    pub fn save(&mut self) -> Result<()> {
        let _lock = self.library_lock()?;
        let current = read_registration(&self.root.join("library.json"))?;
        if current != self.saved_registration {
            let conflict="Library changed in another session. Reopen Waygate before saving.";
            let mut latest:Self=serde_json::from_slice(current.as_deref().ok_or(conflict)?)?;
            let previous:Self=serde_json::from_slice(self.saved_registration.as_deref().ok_or(conflict)?)?;
            // Only a concurrent change of the independent assets field may be
            // rebased. Profile selection and runtime lists must stay coherent.
            let selected=std::mem::replace(&mut latest.assets,previous.assets.clone());
            if self.assets!=previous.assets || serde_json::to_value(&latest)?!=serde_json::to_value(&previous)? {return Err(conflict.into())}
            let mut next=self.clone();
            next.assets=selected;
            next.write_locked()?;
            *self=next;
            return Ok(());
        }
        self.write_locked()
    }

    fn write_locked(&mut self) -> Result<()> {
        let bytes = serde_json::to_vec_pretty(self)?;
        let tmp = self.root.join(format!("library-{}.tmp", stamp()));
        let mut output = fs::File::create_new(&tmp)?;
        let result = (|| -> io::Result<()> {
            output.write_all(&bytes)?;
            output.sync_all()?;
            drop(output);
            fs::rename(&tmp, self.root.join("library.json"))
        })();
        if let Err(error) = result {
            let _ = fs::remove_file(tmp);
            return Err(error.into());
        }
        self.saved_registration = Some(bytes);
        Ok(())
    }
    fn profile_slot(&self, index: usize) -> usize {
        self.profiles[index].storage_slot.unwrap_or(index)
    }
    pub(crate) fn profile_dir(&self, index: usize) -> PathBuf {
        self.root.join(format!("profile-{}", self.profile_slot(index)))
    }
    pub fn dir(&self) -> PathBuf {
        self.profile_dir(self.selected)
    }
    fn next_profile_slot(&self) -> Result<usize> {
        let mut slot = (0..self.profiles.len()).map(|index| self.profile_slot(index))
            .max().map_or(Some(0), |slot| slot.checked_add(1)).ok_or("Profile storage exhausted")?;
        loop {
            match fs::symlink_metadata(self.root.join(format!("profile-{slot}"))) {
                Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(slot),
                Err(error) => return Err(error.into()),
                Ok(_) => slot = slot.checked_add(1).ok_or("Profile storage exhausted")?,
            }
        }
    }
    pub(crate) fn archive_profile(&mut self, index: usize) -> Result<PathBuf> {
        if self.profiles.len() <= 1 {
            return Err("Keep at least one Waygate profile".into());
        }
        if index >= self.profiles.len() {
            return Err("Selected profile no longer exists".into());
        }
        let slot = self.profile_slot(index);
        let source = self.profile_dir(index);
        let source_canonical = source.canonicalize().ok();
        let under_source = |path: &Path| {
            path.starts_with(&source) || source_canonical.as_ref().is_some_and(|root| {
                path.canonicalize().is_ok_and(|value| value.starts_with(root))
            })
        };
        if under_source(&self.assets) || self.engines.iter().any(|path| under_source(path))
            || self.legacy_source.as_ref().is_some_and(|p| under_source(&p.package) || under_source(&p.assets))
            || self.profiles.iter().enumerate().any(|(i, p)| i != index &&
                (p.mods.iter().any(|path| under_source(path))
                    || p.artwork.as_ref().is_some_and(|path| under_source(path))
                    || p.swordfare.as_ref().is_some_and(|p| under_source(&p.package) || under_source(&p.assets))))
        {
            return Err("Another profile or shared resource still uses this profile folder".into());
        }
        let lock = match fs::symlink_metadata(&source) {
            Ok(meta) if meta.is_dir() && !meta.file_type().is_symlink() => {
                let lock_path = source.join("running.lock");
                if lock_path.is_symlink() { return Err("Invalid profile lock path".into()); }
                let lock = fs::OpenOptions::new().write(true).create(true).truncate(false)
                    .open(lock_path)?;
                lock.try_lock().map_err(|_| "Stop this profile before deleting it")?;
                Some(lock)
            }
            Ok(_) => return Err("Invalid profile directory".into()),
            Err(error) if error.kind() == io::ErrorKind::NotFound => None,
            Err(error) => return Err(error.into()),
        };
        let archive_root = self.root.join("deleted-profiles");
        if archive_root.is_symlink() { return Err("Invalid deleted profiles directory".into()); }
        fs::create_dir_all(&archive_root)?;
        let archive = archive_root.join(format!("profile-{slot}-{}", stamp()));
        fs::create_dir(&archive)?;
        let mut record = self.profiles[index].clone();
        record.storage_slot = Some(slot);
        fs::write(archive.join("profile.json"), serde_json::to_vec_pretty(&record)?)?;
        let archived_data = archive.join(format!("profile-{slot}"));
        // Close the lock handle inside the directory before moving it on Windows.
        #[cfg(windows)]
        let had_data = { let active = lock.is_some(); drop(lock); active };
        #[cfg(not(windows))]
        let had_data = lock.is_some();
        if had_data { fs::rename(&source, &archived_data)?; }

        let previous = self.profiles.clone();
        let selected = self.selected;
        for (i, profile) in self.profiles.iter_mut().enumerate() {
            profile.storage_slot.get_or_insert(i);
        }
        self.profiles.remove(index);
        self.selected = if selected > index { selected - 1 } else { selected.min(self.profiles.len() - 1) };
        if let Err(error) = self.save() {
            self.profiles = previous;
            self.selected = selected;
            if had_data && let Err(rollback) = fs::rename(&archived_data, &source) {
                return Err(format!("Could not save library: {error}; profile files remain in {} ({rollback})",
                    archive.display()).into());
            }
            return Err(error);
        }
        Ok(archive)
    }
    fn lock_authorization_profile(&self) -> Result<fs::File> {
        if !self.profile().engine_profile().uses_recaver_settings() {
            return Err("Developer authorization does not apply to Legacy".into());
        }
        if !self.registration_current()? {
            return Err("Library changed in another session. Reload Waygate before changing authorization".into());
        }
        let dir = self.dir();
        let meta = fs::symlink_metadata(&dir)?;
        if !meta.is_dir() || meta.file_type().is_symlink() {
            return Err("Invalid profile authorization directory".into());
        }
        let lock_path = dir.join("running.lock");
        if lock_path.is_symlink() { return Err("Invalid profile lock path".into()); }
        let mut options = fs::OpenOptions::new();
        options.create(true).write(true).truncate(false);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.custom_flags(libc::O_NOFOLLOW);
        }
        let guard = options.open(lock_path)?;
        guard.try_lock().map_err(|_| "Stop the profile before changing developer authorization")?;
        Ok(guard)
    }
    pub(crate) fn store_developer_credential(&self, text: &str) -> Result<()> {
        let _guard = self.lock_authorization_profile()?;
        crate::security_policy::store_credential(&self.dir(), text)
    }
    pub(crate) fn remove_developer_credential(&self) -> Result<()> {
        let _guard = self.lock_authorization_profile()?;
        crate::security_policy::remove_credential(&self.dir())
    }
    pub fn engine_settings(&self) -> NativeSettings {
        NativeSettings::load(&self.dir().join("saves"))
    }

    pub fn set_engine_settings(&self, change: Change) -> Result<()> {
        if !self.profile().engine_profile().uses_recaver_settings() {
            return Err("ReCaver engine settings do not apply to Legacy".into());
        }
        let dir = self.dir();
        fs::create_dir_all(&dir)?;
        let lock = fs::File::create(dir.join("running.lock"))?;
        lock.try_lock()
            .map_err(|_| "Stop the profile before changing engine settings.")?;
        engine_settings::write(&dir.join("saves"), change)
    }

    pub fn profile(&self) -> &Profile {
        &self.profiles[self.selected]
    }
    pub fn backups(&self) -> Vec<PathBuf> {
        let mut entries: Vec<_> = fs::read_dir(self.dir())
            .into_iter()
            .flatten()
            .flatten()
            .map(|e| e.path())
            .filter(|p| {
                p.file_name()
                    .unwrap()
                    .to_string_lossy()
                    .starts_with("backup-")
                    && p.join("saves").is_dir()
            })
            .collect();
        entries.sort_unstable_by(|a, b| b.cmp(a));
        entries
    }
    // A restored copy never writes into a live profile or its mod inventory.
    pub fn fork(&mut self, backup: Option<&Path>, extra: Option<PathBuf>) -> Result<()> {
        let mut profile = self.profile().clone();
        // Authorization is a deliberate per-instance request, never inherited.
        profile.launch_options.security = Default::default();
        if let Some(m) = extra {
            if profile.mods.iter().any(|p| p.file_name() == m.file_name()) {
                return Err("Mod already installed".into());
            }
            profile.mods.push(m);
        }
        let next = self.profiles.len();
        let slot = self.next_profile_slot()?;
        let dest = self.root.join(format!("profile-{slot}"));
        if dest.exists() {
            return Err("Profile directory already exists".into());
        }
        let stage = self.root.join(format!("copy-{}", stamp()));
        fs::create_dir(&stage)?;
        fs::create_dir(stage.join("mods"))?;
        if let Some(b) = backup {
            copy_dir(&b.join("saves"), &stage.join("saves"))?;
        } else {
            engine_settings::copy_preferences(&self.dir().join("saves"), &stage.join("saves"))?;
        }
        for (i, m) in profile.mods.iter_mut().enumerate() {
            let name = m.file_name().ok_or("Invalid mod directory")?.to_owned();
            let target = stage.join("mods").join(&name);
            copy_dir(m, &target)?;
            if let Some(b) = backup {
                let data = target.join("data");
                if data.is_dir() {
                    fs::remove_dir_all(&data)?;
                }
                let original = b.join(format!("mod-{i}"));
                if original.is_dir() {
                    copy_dir(&original, &data)?;
                }
            }
            *m = dest.join("mods").join(name);
        }
        profile.title = format!("{} · {}", profile.title, next + 1);
        fs::rename(stage, dest)?;
        profile.storage_slot = Some(slot);
        self.profiles.push(profile);
        self.selected = next;
        self.save()
    }
    pub fn backup(&self) -> Result<()> {
        let d = self.dir();
        fs::create_dir_all(d.join("saves"))?;
        let guard = fs::File::create(d.join("running.lock"))?;
        guard.try_lock()?;
        let target = d.join(format!(".pending-{}", stamp()));
        fs::create_dir(&target)?;
        copy_dir(&d.join("saves"), &target.join("saves"))?;
        for (i, m) in self.profile().mods.iter().enumerate() {
            let data = m.join("data");
            if data.is_dir() {
                copy_dir(&data, &target.join(format!("mod-{i}")))?;
            }
        }
        fs::rename(&target, d.join(format!("backup-{}", stamp())))?;
        Ok(())
    }
    pub fn import(&mut self, path: &Path) -> Result<()> {
        self.import_progress(path, &|_| {}).map(|_| ())
    }
    pub fn import_package(
        &mut self,
        path: &Path,
        listing: Option<&crate::store::Listing>,
    ) -> Result<()> {
        let mut p = path.canonicalize()?;
        let name = if p.is_dir() {
            p.file_name()
        } else {
            p.file_stem()
        }
        .and_then(|n| n.to_str())
        .ok_or("Invalid import name")?
        .to_owned();
        if listing.is_none() && p.is_file()
            && (p.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("exe"))
                || matches!(name.as_str(), "ReCaver-nightly" | "ReCaver-light")
                || (!cfg!(windows) && crate::engines::verify_executable_format(&p).is_ok()))
        {
            return self.register(&p);
        }
        let mut extracted = None;
        if p.is_file() {
            let stage = Stage(self.root.join(format!("import-{}", stamp())));
            unpack(&p, &stage.0)?;
            p = stage.0.clone();
            extracted = Some(stage);
            if !has_manifest(&p) && !p.join("mods").is_dir() {
                let visible: Vec<_> = fs::read_dir(&p)?
                    .flatten()
                    .filter(|e| {
                        !e.file_name().to_string_lossy().starts_with('.')
                            && e.file_name() != "__MACOSX"
                    })
                    .collect();
                if visible.len() == 1 && visible[0].file_type()?.is_dir() {
                    p = visible[0].path()
                }
            }
        }
        let dirs = package_dirs(&p)?;
        if dirs.is_empty() {
            if listing.is_some() {
                return Err("Downloaded package has no mod manifest".into());
            }
            // Explicitly selected input can be a partial resource export. In
            // contrast, startup auto-discovery requires a recognizable layout.
            let selected = resources(&p).unwrap_or(p);
            crate::assets::validate(&selected)?;
            let old = self.assets.clone();
            self.assets = selected;
            if let Some(stage) = extracted.take() {
                let relative = self.assets.strip_prefix(&stage.0)?.to_owned();
                let installed = self.root.join(format!("assets-{}", stamp()));
                fs::rename(&stage.0, &installed)?;
                self.assets = installed.join(relative);
            }
            if let Err(e) = self.save() {
                self.assets = old;
                return Err(e);
            }
            return Ok(());
        }
        let m = manifest(&dirs[0])?;
        let meta = if m.meta.id.is_some() || m.meta.name.is_some() {
            m.meta
        } else {
            m.root
        };
        let id = meta.id.unwrap_or_else(|| name.clone());
        if let Some(e) = listing {
            if e.official && (id != e.id || meta.version != e.version) {
                return Err("Signed catalog ID or version mismatch".into());
            }
        }
        let next = self.profiles.len();
        let slot = self.next_profile_slot()?;
        let dest = self.root.join(format!("profile-{slot}"));
        if dest.exists() {
            return Err("Profile directory already exists".into());
        }
        let stage = Stage(self.root.join(format!("install-{}", stamp())));
        fs::create_dir_all(stage.0.join("mods"))?;
        let mut profile = Profile {
            title: listing
                .map(|v| v.name.clone())
                .or(meta.name)
                .unwrap_or_else(|| id.clone()),
            mod_id: listing.map(|v| v.id.clone()).unwrap_or_else(|| id.clone()),
            version: listing.map(|v| v.version.clone()).unwrap_or(meta.version),
            description: listing
                .map(|v| {
                    if v.long.is_empty() {
                        v.description.clone()
                    } else {
                        v.long.clone()
                    }
                })
                .unwrap_or(meta.description),
            source: listing
                .map(|v| v.source().to_owned())
                .unwrap_or_else(|| "Local".into()),
            ..Default::default()
        };
        let mut ids = std::collections::HashSet::new();
        for (i, dir) in dirs.iter().enumerate() {
            let raw = if i == 0 {
                &id
            } else {
                dir.file_name().and_then(|v| v.to_str()).unwrap_or("")
            };
            let folder: String = raw
                .chars()
                .map(|c| {
                    if c.is_ascii_alphanumeric() || "._-".contains(c) {
                        c
                    } else {
                        '_'
                    }
                })
                .collect();
            if folder.trim_matches('.').is_empty() {
                return Err("Invalid mod identifier".into());
            }
            let target = stage.0.join("mods").join(&folder);
            if target.starts_with(dir) {
                return Err("Recursive import".into());
            }
            copy_dir(dir, &target)?;
            if !target.join("mod.toml").exists() && !target.join("properties.toml").exists() {
                let mut table = toml::Table::new();
                table.insert("id".into(), folder.clone().into());
                fs::write(
                    target.join("mod.toml"),
                    format!("[mod]\n{}", toml::to_string(&table)?),
                )?;
            }
            if let Err(e) = validate_mod(&target, &mut ids, true) {
                profile.blocked = Some(e.to_string())
            }
            profile.mods.push(dest.join("mods").join(folder));
        }
        if p.join("saves").is_dir() {
            copy_dir(&p.join("saves"), &stage.0.join("saves"))?;
        }
        if let Some(icon) = listing
            .and_then(|e| e.art.clone())
            .into_iter()
            .chain(std::iter::once(p.join("icon.png")))
            .chain(dirs.iter().map(|d| d.join("icon.png")))
            .find(|v| v.is_file() && !v.is_symlink())
        {
            fs::copy(icon, stage.0.join("icon.png"))?;
            profile.artwork = Some(dest.join("icon.png"));
        }
        if let Some(item) = listing {
            if let Some((index, previous)) =
                self.profiles.iter().enumerate().rev().find(|(_, old)| {
                    old.mod_id == item.id
                        && old.source == item.source()
                        && old.version != item.version
                })
            {
                let old = self.profile_dir(index);
                let lock = fs::File::create(old.join("running.lock"))?;
                lock.try_lock()?;
                overlay_progress(&old.join("saves"), &stage.0.join("saves"))?;
                for m in &previous.mods {
                    let path = stage
                        .0
                        .join("mods")
                        .join(m.file_name().ok_or("Missing mod filename")?);
                    if path.is_dir() {
                        overlay_progress(&m.join("data"), &path.join("data"))?;
                    }
                }
                profile.light = previous.light;
                profile.engine_profile = previous.engine_profile;
                profile.legacy_resolution = previous.legacy_resolution;
                profile.legacy_presentation = previous.legacy_presentation;
                profile.legacy_edge_smoothing = previous.legacy_edge_smoothing;
                profile.launch_options = previous.launch_options;
                profile.disabled = profile.mods.iter().enumerate()
                    .filter_map(|(i, item)| previous.disabled.iter()
                        .any(|&j| previous.mods.get(j).is_some_and(|old| old.file_name() == item.file_name()))
                        .then_some(i))
                    .collect();
            }
        }
        fs::rename(&stage.0, &dest)?;
        profile.storage_slot = Some(slot);
        self.profiles.push(profile);
        self.selected = next;
        self.save()
    }
    pub(crate) fn launch(
        &self,
        smoke: bool,
        mut status: impl FnMut(LaunchStatus),
        controls: std::sync::mpsc::Receiver<SessionCommand>,
    ) -> Result<LaunchOutcome> {
        let profile = self.profile();
        let d = self.dir();
        let choice = profile.engine_profile();
        if !self.registration_current()? {
            return Err("Library changed in another session. Refresh Waygate before launching.".into());
        }
        if choice == EngineProfile::Legacy {
            if !crate::swordfare::available() {
                return Err(crate::swordfare::unavailable_message().into());
            }
            // Diagnostic sessions may run only on disposable saves.
            // A live session cannot touch existing saves without explicit UI consent.
            let consent = controls.try_recv().ok();
            if !smoke && !matches!(consent, Some(SessionCommand::LegacySaveRiskAccepted)) {
                return Err("Acknowledge the Legacy save warning and mod notice before launching".into());
            }
            crate::assets::startup(&self.assets)?;
            let mods = if !smoke || matches!(consent, Some(SessionCommand::LegacySmokeTrustInstalledMods)) {
                legacy_instance_mods(profile, &d)?
            } else {
                crate::swordfare::InstanceMods::default()
            };
            let stock = crate::swordfare::Profile {
                package: self.legacy_engine().ok_or("Add the stock ARM64 engine library in Settings → Engine")?,
                assets: self.assets.clone(),
                resolution: profile.legacy_resolution(),
                presentation: profile.legacy_presentation(),
                edge_smoothing: profile.legacy_edge_smoothing,
            };
            if smoke {
                let stage = Stage(std::env::temp_dir().join(format!(
                    "waygate-legacy-smoke-{}-{}", std::process::id(), stamp())));
                fs::create_dir(&stage.0)?;
                let saves = stage.0.join("saves");
                fs::create_dir(&saves)?;
                return crate::swordfare::launch_registered(
                    &stock, &stage.0.join("runtime"), Some(&saves), &mods, status, controls, true);
            }
            fs::create_dir_all(&d)?;
            let _lock = fs::OpenOptions::new().create(true).write(true).truncate(false)
                .open(d.join("running.lock"))?;
            _lock.try_lock().map_err(|_| "This instance is already running")?;
            let saves = d.join("saves");
            fs::create_dir_all(&saves)?;
            return crate::swordfare::launch_registered(
                &stock, &d.join("legacy-runtime"), Some(&saves), &mods,
                status, controls, false,
            );
        }
        let light = choice == EngineProfile::Light;
        let configured = self.engine(light);
        if !configured.is_file() {
            return Err("Drop the selected runtime into Waygate first".into());
        }
        // The path passed to the process must be the actual verified executable,
        // even if an older library registration used a relative path or symlink.
        let resolved=configured.canonicalize()?;
        let exe=resolved.as_path();
        let assets = &self.assets;
        let (identity, warning) = self.launch_engine_identity(light)?;
        let manual_allowed=warning.is_some();
        if let Some(warning) = warning {
            if smoke { return Err(format!("Manual engine confirmation required: {warning}").into()); }
            status(LaunchStatus::EngineTrustWarning(warning));
            match controls.recv() {
                Ok(SessionCommand::Continue) => {},
                Ok(SessionCommand::TrustEngineExact) => self.remember_selected_engine(light,&identity)?,
                Ok(_) => return Ok(LaunchOutcome::Cancelled),
                Err(_) => return Err("Manual engine changed or lacks a recorded identity; explicit confirmation required.".into()),
            }
        }
        let detected = self.launch_engine_capabilities(light, &identity, manual_allowed);
        let standalone_reason = match &detected {
            Err(err) => Some(format!("Could not establish Waygate protocol compatibility: {err}.")),
            Ok(_) if crate::assets::validate(assets).is_err() => Some("No shared resource directory is available.".into()),
            _ => None,
        };
        if let Some(reason) = standalone_reason {
            if smoke { return Err(format!("Standalone confirmation required: {reason}").into()); }
            self.recheck_launch_identity(light, &identity)?;
            status(LaunchStatus::EngineWarning(format!("{reason} Continue to open the executable directly as a standalone application. Waygate profile assets, mods, saves and settings will not be passed. Close the game normally to save progress; Stop only stops tracking the process.")));
            match controls.recv() {
                Ok(SessionCommand::Continue) => {},
                Ok(_) => return Ok(LaunchOutcome::Cancelled),
                Err(_) => return Err("Standalone execution requires explicit confirmation.".into()),
            }
            self.recheck_launch_identity(light, &identity)?;
            if configured.canonicalize()?!=resolved {return Err("Engine path changed during approval".into());}
            let mut child = Command::new(exe).current_dir(exe.parent().ok_or("Engine has no parent directory")?).spawn()?;
            status(LaunchStatus::Message("Standalone process running (launcher protocol unavailable). Close it normally.".into()));
            loop {
                if let Some(code) = child.try_wait()? {
                    return if code.success() { Ok(LaunchOutcome::Closed) } else {
                        Err(format!("Standalone engine exited ({code})").into())
                    };
                }
                match controls.try_recv() {
                    Ok(SessionCommand::Stop) | Err(std::sync::mpsc::TryRecvError::Disconnected) => {
                        // An unqualified process may be saving. Never force-kill
                        // it merely because Waygate stopped tracking it.
                        std::thread::spawn(move || { let _ = child.wait(); });
                        return Ok(LaunchOutcome::Detached);
                    }
                    _ => {}
                }
                std::thread::sleep(std::time::Duration::from_millis(100));
            }
        }
        let detected = detected?;
        let native_preflight = detected.capabilities.native_mod_preflight;
        let structured = detected.capabilities.startup_v1;
        let aegis_v1 = detected.capabilities.aegis_policy_v1;
        use crate::security_policy::{RequestedProfile, SessionPolicy};
        let requested = if smoke { RequestedProfile::Protected } else { profile.launch_options.security.profile };
        let mut session_policy = if aegis_v1 { SessionPolicy::Awaiting } else { SessionPolicy::Unsupported };
        status(LaunchStatus::SecurityPolicy(session_policy));
        let lacks_menu = crate::assets::startup(assets).is_err();
        let lacks_gamedata = !assets.join("gamedata.gdata").is_file();
        if lacks_menu || lacks_gamedata {
            if smoke { return Err("Incomplete startup resources require explicit confirmation.".into()); }
            let missing = match (lacks_menu, lacks_gamedata) {
                (true,true) => "menu.scene and gamedata.gdata",
                (true,false) => "menu.scene",
                _ => "gamedata.gdata",
            };
            status(LaunchStatus::EngineWarning(format!("Resources appear incomplete: {missing}. Continue to let the engine attempt loading them; the previous installation remains untouched.")));
            match controls.recv() {
                Ok(SessionCommand::Continue) => {},
                Ok(_) => return Ok(LaunchOutcome::Cancelled),
                Err(_) => return Err("Incomplete startup resources require explicit confirmation.".into()),
            }
            self.recheck_launch_identity(light, &identity)?;
        }
        let mut cmd = engine_command(exe);
        for (flag, dir) in [
            ("--data-dir", "data"),
            ("--save-dir", "saves"),
            ("--cache-dir", "cache"),
        ] {
            let path = d.join(dir);
            fs::create_dir_all(&path)?;
            cmd.arg(flag).arg(path);
        }
        let _lock = fs::File::create(d.join("running.lock"))?;
        _lock.try_lock()?;
        cmd.current_dir(&d)
            .arg("--assets")
            .arg(assets)
            .args(["--strict-mods", "--rcsp-stdio-v1"]);
        if native_preflight {
            cmd.arg("--rcsp-native-mod-preflight-v1");
        }
        // Native render_backend.txt is authoritative. Legacy library.json's false
        // meant Auto, and true already matches the default when no native preference exists.
        let renderer = NativeSettings::load(&d.join("saves")).renderer(light);
        cmd.args(["--backend", renderer.token()]);
        profile.launch_options.apply(&mut cmd, renderer, smoke, aegis_v1);
        let mut ids = std::collections::HashSet::new();
        for (index, m) in profile.mods.iter().enumerate() {
            if profile.disabled.contains(&index) {
                continue;
            }
            if !m.is_dir() {
                return Err("Missing mod".into());
            }
            validate_mod(m, &mut ids, native_preflight)?;
            cmd.arg("--mod-path").arg(m);
        }
        if smoke {
            cmd.args(["--window", "480x320", "--frames", "600"]);
        }
        let launch_id = format!("{}-{}", std::process::id(), stamp());
        cmd.env("WAYGATE_LAUNCH_ID", &launch_id);
        let log_path = d.join("engine.log");
        let mut log = fs::File::create(log_path)?;
        writeln!(log, "Launch {launch_id} executable={} cwd={} renderer={} assets={}",
                 exe.display(), d.display(), renderer.token(), assets.display())?;
        writeln!(log, "{}", session_policy.label())?;
        let mut startup_log = log.try_clone()?;
        let mut startup = crate::startup::Startup::default();
        self.recheck_launch_identity(light, &identity)?;
        if configured.canonicalize()?!=resolved {return Err("Engine path changed during verification".into());}
        let mut game = cmd
            .stderr(Stdio::piped())
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()?;
        let mut input = game.stdin.take().unwrap();
        let mut stdout = game.stdout.take().unwrap();
        let mut stderr = game.stderr.take().unwrap();
        let mut output = crate::session_pipe::Lines::default();
        let mut errors = crate::session_pipe::Lines::default();
        let mut confirmed = false;
        let mut pong = false;
        let mut connected = false;
        let mut next_ping = std::time::Instant::now() + std::time::Duration::from_secs(5);
        let mut deadline = std::time::Instant::now() + std::time::Duration::from_secs(45);
        let mut warned = false;
        let mut awaiting_decision = false;
        let mut cancelled = false;
        let mut refusal = None;
        let mut stopping = None;
        let shutdown_timeout = std::time::Duration::from_secs(if cfg!(test) { 2 } else { 15 });
        loop {
            let exited = game.try_wait()?;
            let mut signals = Vec::new();
            let mut events = Vec::new();
            let read = errors.pump(&mut stderr, exited.is_some(), |line| {
                let _ = log.write_all(line);
                if let Some(signal) = backend_line(&String::from_utf8_lossy(line)) {
                    signals.push(signal);
                }
            }).and_then(|_| output.pump(&mut stdout, exited.is_some(), |line| {
                if let Some(raw) = line.strip_prefix(b"RCSP/1 ") {
                    let event = String::from_utf8_lossy(raw);
                    events.push(event.trim_end_matches(['\r','\n']).to_owned());
                }
            }));
            if let Err(error) = read {
                let _ = game.kill();
                let _ = game.wait();
                return Err(format!("Reading ReCaver diagnostics failed: {error}").into());
            }
            for signal in signals {
                // In-game settings may intentionally switch backends after a successful boot.
                if confirmed {
                    continue;
                }
                if signal != Some(renderer) {
                    let _ = game.kill();
                    let _ = game.wait();
                    return Err(backend_failure(renderer).into());
                }
                confirmed = true;
                status(LaunchStatus::Message(format!(
                    "Renderer: {}",
                    renderer.label()
                )));
            }
            for event in events {
                if let Some(raw) = event.strip_prefix("startup-v1 ") {
                    startup.record(raw, &launch_id, &mut startup_log);
                    continue;
                }
                if let Some(raw) = event.strip_prefix("aegis-policy-v1 ") {
                    // Accept only a bounded, internally consistent report from
                    // an engine that advertised this optional capability after
                    // existing trust validation. Never echo raw payloads.
                    if aegis_v1 {
                        let next = SessionPolicy::parse(raw);
                        session_policy = next.filter(|n| session_policy.accepts(*n, requested)).unwrap_or(SessionPolicy::Unconfirmed);
                        writeln!(log, "{}", session_policy.label())?;
                        status(LaunchStatus::SecurityPolicy(session_policy));
                    }
                    continue;
                }
                match event.as_str() {
                    "ready" => {
                        let _ = input.write_all(b"?");
                    }
                    "pong" => {
                        pong = true;
                    }
                    "cancelled" if native_preflight && !connected => cancelled = true,
                    _ => {
                        if let Some(payload) = event.strip_prefix("native-mod-warning ") {
                            if !native_preflight || warned || connected || cancelled {
                                let _ = game.kill();
                                let _ = game.wait();
                                return Err(
                                    "Unexpected native compatibility warning from ReCaver".into()
                                );
                            }
                            let warning = match parse_native_warning(payload) {
                                Ok(warning) => warning,
                                Err(_) => {
                                    let _ = game.kill();
                                    let _ = game.wait();
                                    return Err(
                                        "Invalid native compatibility warning from ReCaver".into(),
                                    );
                                }
                            };
                            warned = true;
                            awaiting_decision = !smoke;
                            deadline =
                                std::time::Instant::now() + std::time::Duration::from_secs(125);
                            if smoke {
                                refusal = Some("Smoke test cannot approve skipping native mods");
                                let _ = input.write_all(b"Q");
                            } else {
                                status(LaunchStatus::NativeWarning(warning));
                            }
                        } else {
                            status(LaunchStatus::Message(event));
                        }
                    }
                }
            }
            if pong && confirmed && startup.ready(structured) && !connected && !awaiting_decision && !cancelled {
                connected = true;
                if session_policy == SessionPolicy::Awaiting {
                    session_policy = SessionPolicy::Unconfirmed;
                    writeln!(log, "{}", session_policy.label())?;
                    status(LaunchStatus::SecurityPolicy(session_policy));
                }
                if smoke {
                    stopping = Some(std::time::Instant::now() + shutdown_timeout);
                    let _ = input.write_all(b"Q");
                }
                status(LaunchStatus::Message("pong".into()));
            }
            if connected && stopping.is_none() && !smoke && std::time::Instant::now() >= next_ping {
                let _ = input.write_all(b"?");
                next_ping = std::time::Instant::now() + std::time::Duration::from_secs(5);
            }
            match controls.try_recv() {
                Ok(SessionCommand::Continue) if awaiting_decision => {
                    let _ = input.write_all(b"C");
                    awaiting_decision = false;
                    deadline = std::time::Instant::now() + std::time::Duration::from_secs(45);
                }
                Ok(SessionCommand::Stop) if stopping.is_none() => {
                    stopping = Some(std::time::Instant::now() + shutdown_timeout);
                    let _ = input.write_all(b"Q");
                    if awaiting_decision {
                        awaiting_decision = false;
                        cancelled = true;
                        deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
                    }
                }
                Err(std::sync::mpsc::TryRecvError::Disconnected) if awaiting_decision => {
                    let _ = input.write_all(b"Q");
                    awaiting_decision = false;
                    cancelled = true;
                    deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
                }
                _ => {}
            }
            if let Some(code) = exited {
                if let Some(message) = refusal {
                    return Err(message.into());
                }
                if cancelled
                {
                    return Ok(LaunchOutcome::Cancelled);
                }
                if !connected && let Some(failure) = startup.failure(assets) {
                    return Err(format!("{failure} ({code})").into());
                }
                if !confirmed && code.success() {
                    return Err(backend_failure(renderer).into());
                }
                if !code.success() || !connected {
                    return Err(format!("Session ended ({code}). Check the session log.").into());
                }
                break;
            }
            if stopping.is_some_and(|end| std::time::Instant::now() >= end) {
                game.kill()?;
                game.wait()?;
                return Err("Engine did not respond to shutdown and was terminated".into());
            }
            if !connected && std::time::Instant::now() >= deadline {
                let _ = game.kill();
                let _ = game.wait();
                if let Some(message) = refusal {
                    return Err(message.into());
                }
                if cancelled || awaiting_decision {
                    return Ok(LaunchOutcome::Cancelled);
                }
                if let Some(failure) = startup.failure(assets) {
                    return Err(failure.into());
                }
                return Err(
                    "The engine did not confirm a ready session. Check the session log.".into(),
                );
            }
            std::thread::sleep(std::time::Duration::from_millis(30));
        }
        Ok(LaunchOutcome::Closed)
    }
}
// Some RCSP/1 engines only report the negotiated renderer on stderr.
fn backend_line(line: &str) -> Option<Option<Renderer>> {
    if let Some(token) = line.trim().strip_prefix("[Renderer] Active backend ") {
        return Some(Renderer::parse(token));
    }
    (line.contains("[Vulkan] Vulkan window unavailable")
        || line.contains("[Vulkan] backend init failed")
        || line.contains("[Vulkan] Vulkan window without an active Vulkan backend"))
    .then_some(None)
}

fn backend_failure(renderer: Renderer) -> String {
    if renderer == Renderer::Vulkan {
        "Vulkan did not initialize. Waygate stopped the launch without accepting an OpenGL fallback. Check the session log and Vulkan driver, or select OpenGL 1 (Legacy) in Engine & display.".into()
    } else {
        format!(
            "{} did not initialize. Check the session log.",
            renderer.label()
        )
    }
}

pub(crate) fn stamp() -> u128 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos()
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn rejects_repeated_ids_and_foreign_native_files() -> Result<()> {
        let root = env::temp_dir().join(format!("waygate-manifest-{}", stamp()));
        fs::create_dir(&root)?;
        let mut ids = std::collections::HashSet::new();
        fs::write(root.join("mod.toml"), "[mod]\nid='local.mod'")?;
        validate_mod(&root, &mut ids, false)?;
        assert!(validate_mod(&root, &mut ids, false).is_err());
        fs::write(
            root.join("properties.toml"),
            "[entry]\nnative='foreign.bin'",
        )?;
        fs::remove_file(root.join("mod.toml"))?;
        fs::write(root.join("foreign.bin"), b"invalid")?;
        assert!(validate_mod(&root, &mut ids, false).is_err());
        validate_mod(&root, &mut ids, true)?;
        fs::write(root.join("properties.toml"), "[entry]\nnative='../'")?;
        assert!(validate_mod(&root, &mut ids, true).is_err());
        fs::write(root.join("classes.dex"), b"dex")?;
        fs::write(root.join("properties.toml"), "[mod]\nid='android'")?;
        assert!(validate_mod(&root, &mut ids, true).is_err());
        fs::remove_dir_all(root)?;
        Ok(())
    }

    #[test]
    fn archive_keeps_other_profile_paths_and_saves() -> Result<()> {
        let root = env::temp_dir().join(format!("waygate-profile-archive-{}", stamp()));
        let _stage = Stage(root.clone());
        for slot in 0..3 {
            fs::create_dir_all(root.join(format!("profile-{slot}/saves")))?;
            fs::write(root.join(format!("profile-{slot}/saves/test.gplayer")), [slot as u8])?;
        }
        let mut lib = Library {
            root: root.clone(),
            profiles: vec![Profile::default(); 3],
            selected: 2,
            ..Default::default()
        };
        lib.profiles[0].mods.push(root.join("profile-1/mods/shared"));
        assert!(lib.archive_profile(1).is_err());
        lib.profiles[0].mods.clear();

        let lock = fs::File::create(root.join("profile-1/running.lock"))?;
        lock.try_lock()?;
        assert!(lib.archive_profile(1).is_err());
        drop(lock);

        let archive = lib.archive_profile(1)?;
        assert_eq!(fs::read(archive.join("profile-1/saves/test.gplayer"))?, [1]);
        assert!(archive.join("profile.json").is_file());
        assert!(!root.join("profile-1").exists());
        assert_eq!(lib.selected, 1);
        assert_eq!(lib.dir(), root.join("profile-2"));
        assert_eq!(fs::read(lib.dir().join("saves/test.gplayer"))?, [2]);
        let mut saved: Library = serde_json::from_slice(&fs::read(root.join("library.json"))?)?;
        saved.saved_registration = read_registration(&root.join("library.json"))?;
        saved.root = root;
        assert_eq!(saved.dir(), lib.dir());
        assert_eq!(saved.next_profile_slot()?, 3);
        saved.archive_profile(0)?;
        assert!(saved.archive_profile(0).is_err());
        Ok(())
    }

    #[cfg(unix)]
    #[test]
    fn missing_desktop_entries_reach_preflight_but_must_stay_inside_mod() -> Result<()> {
        let root = env::temp_dir().join(format!("waygate-missing-native-{}", stamp()));
        let _stage = Stage(root.clone());
        let pkg = root.join("mod");
        fs::create_dir_all(&pkg)?;
        let write = |entry: &str| fs::write(pkg.join("mod.toml"), format!("[entry]\nnative='{entry}'\n"));
        write("libsample.so")?;
        assert!(validate_mod(&pkg, &mut Default::default(), true).is_ok());
        assert!(validate_mod(&pkg, &mut Default::default(), false).is_err());
        write("../absent.so")?;
        assert!(validate_mod(&pkg, &mut Default::default(), true).is_err());
        std::os::unix::fs::symlink(&root, pkg.join("escape"))?;
        write("escape/missing.so")?;
        assert!(validate_mod(&pkg, &mut Default::default(), true).is_err());
        std::os::unix::fs::symlink(root.join("not-present"), pkg.join("broken"))?;
        write("broken/missing.so")?;
        assert!(validate_mod(&pkg, &mut Default::default(), true).is_err());
        Ok(())
    }

    #[test]
    fn classifies_only_old_native_cache_messages_as_launchable() {
        let mut p = Profile {
            blocked: Some("Incompatible native library for x86_64: old cache".into()),
            ..Default::default()
        };
        assert_eq!(p.blocked_reason(), None);
        p.blocked = Some("Android package requires a desktop port".into());
        assert!(p.blocked_reason().is_some());
    }

    #[test]
    fn native_warning_is_structured_and_does_not_accept_unknown_actions() -> Result<()> {
        let packet = r#"{"host":"Linux x86-64","mods":[{"id":"fixture","name":"Fixture","targets":["Android ARM64"],"continue":"skip-mod"}]}"#;
        let warning = parse_native_warning(packet)?;
        assert_eq!(warning.mods[0].targets, ["Android ARM64"]);
        assert!(matches!(warning.mods[0].action, ForeignModAction::SkipMod));
        assert!(parse_native_warning(&packet.replace("skip-mod", "allow")).is_err());
        assert!(parse_native_warning(r#"{"host":"Linux","mods":[]}"#).is_err());
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn native_preflight_waits_for_continue_and_smoke_never_approves() -> Result<()> {
        use std::os::unix::fs::PermissionsExt;
        use std::sync::mpsc::channel;
        let root = env::temp_dir().join(format!("waygate-handshake-{}", stamp()));
        let _stage = Stage(root.clone());
        fs::create_dir_all(root.join("assets"))?;
        fs::write(root.join("assets/menu.scene"), b"fixture")?;
        fs::write(root.join("assets/gamedata.gdata"), b"")?;
        let exe = root.join("ReCaver-nightly");
        fs::write(
            &exe,
            r#"#!/bin/sh
if [ "$1" = "--capabilities-json" ]; then
    printf '%s\n' '[Developer build] Diagnostic banner' '{"rcsp":1,"variant":"nightly","explicitMods":true,"nativeModPreflight":true}'
    exit 0
fi
case " $* " in
    *" --rcsp-native-mod-preflight-v1 "*" --mod-path "*"mods/fixture"*) ;;
    *) exit 2;;
esac
printf '%s\n' 'RCSP/1 hello' 'RCSP/1 native-mod-warning {"host":"Linux x86-64","mods":[{"id":"fixture","name":"Fixture","targets":["Android ARM64"],"continue":"skip-mod"}]}'
if [ "$(head -c 1)" != C ]; then
    printf '%s\n' 'RCSP/1 cancelled'
    exit 8
fi
touch initialized
printf '%s\n' '[Renderer] Active backend vulkan' >&2
printf '%s\n' 'RCSP/1 ready'
[ "$(head -c 1)" = '?' ] || exit 1
printf '%s\n' 'RCSP/1 pong'
[ "$(head -c 1)" = Q ] || exit 1
if [ -f hang ]; then exec sleep 30; fi
"#,
        )?;
        fs::set_permissions(&exe, fs::Permissions::from_mode(0o700))?;
        let pkg=root.join("profile-0/mods/fixture");
        fs::create_dir_all(pkg.join("libraries/arm64-v8a"))?;
        fs::write(pkg.join("mod.toml"),"[mod]\nid='fixture'\n[entry]\nnative='libfixture.so'\n")?;
        let mut android=[0u8;20];
        android[..7].copy_from_slice(b"\x7fELF\x02\x01\x01");
        android[16..20].copy_from_slice(&[3,0,183,0]);
        fs::write(pkg.join("libraries/arm64-v8a/libfixture.so"),android)?;
        let mut lib = Library {
            root: root.clone(),
            assets: root.join("assets"),
            profiles: vec![Profile { mods:vec![pkg], ..Profile::default() }],
            ..Default::default()
        };
        lib.import(&exe)?;
        assert_eq!(lib.runtimes.registered.len(), 1);
        assert_eq!(lib.engine(false), exe.canonicalize()?);
        let (registered,warning)=lib.launch_engine_identity(false)?;
        assert!(warning.is_some());
        lib.remember_selected_engine(false,&registered)?;
        assert!(lib.verified_engine_capabilities(false).is_ok());
        let saved: Library = serde_json::from_slice(&fs::read(root.join("library.json"))?)?;
        assert_eq!(saved.runtimes.registered[0].sha256, lib.runtimes.registered[0].sha256);
        let marker = lib.dir().join("initialized");
        for command in [SessionCommand::Stop, SessionCommand::Continue] {
            let approve = matches!(command, SessionCommand::Continue);
            let (tx, rx) = channel();
            let result = lib.launch(
                false,
                |event| match event {
                    LaunchStatus::NativeWarning(_) => {
                        assert!(!marker.exists());
                        tx.send(if approve {
                            SessionCommand::Continue
                        } else {
                            SessionCommand::Stop
                        })
                        .unwrap();
                    }
                    LaunchStatus::Message(message) if message == "pong" => {
                        tx.send(SessionCommand::Stop).unwrap();
                    }
                    _ => {}
                },
                rx,
            )?;
            if approve {
                assert_eq!(result, LaunchOutcome::Closed);
                assert!(marker.is_file());
                fs::remove_file(&marker)?;
            } else {
                assert_eq!(result, LaunchOutcome::Cancelled);
                assert!(!marker.exists());
            }
        }
        // A compatible manual replacement is not an authorization failure.
        let original = fs::read(&exe)?;
        let mut replacement = original.clone();
        replacement.extend_from_slice(b"\n# A different developer build\n");
        fs::write(&exe, &replacement)?;
        assert!(lib.verified_engine_capabilities(false).is_err());
        for approve in [false, true] {
            let (tx, rx) = channel();
            let mut warned = false;
            let result = lib.launch(false, |event| match event {
                LaunchStatus::EngineTrustWarning(_) => {
                    assert!(!marker.exists());
                    warned = true;
                    tx.send(if approve { SessionCommand::Continue } else { SessionCommand::Stop }).unwrap();
                }
                LaunchStatus::NativeWarning(_) => tx.send(SessionCommand::Continue).unwrap(),
                LaunchStatus::Message(m) if m == "pong" => tx.send(SessionCommand::Stop).unwrap(),
                _ => {}
            }, rx)?;
            assert!(warned);
            if approve {
                assert_eq!(result, LaunchOutcome::Closed);
                assert!(marker.is_file());
                fs::remove_file(&marker)?;
            } else {
                assert_eq!(result, LaunchOutcome::Cancelled);
                assert!(!marker.exists());
            }
        }
        let (tx, rx) = channel();
        let error = lib.launch(false, |event| {
            if let LaunchStatus::EngineTrustWarning(_) = event {
                fs::write(&exe, b"#!/bin/sh\n# Changed during approval\nexit 1").unwrap();
                tx.send(SessionCommand::Continue).unwrap();
            }
        }, rx).unwrap_err();
        assert!(error.to_string().contains("changed during approval"));
        assert!(!marker.exists());
        fs::write(&exe, original)?;
        let (_tx, rx) = channel();
        let error = lib.launch(true, |_| {}, rx).unwrap_err();
        assert!(error.to_string().contains("cannot approve"));
        assert!(!marker.exists());
        fs::write(lib.dir().join("hang"), b"")?;
        let (tx, rx) = channel();
        let error = lib
            .launch(
                false,
                |event| match event {
                    LaunchStatus::NativeWarning(_) => tx.send(SessionCommand::Continue).unwrap(),
                    LaunchStatus::Message(m) if m == "pong" => {
                        tx.send(SessionCommand::Stop).unwrap()
                    }
                    _ => {}
                },
                rx,
            )
            .unwrap_err();
        assert!(error.to_string().contains("terminated"));
        fs::remove_file(&marker)?;
        assert!(!marker.exists());
        Ok(())
    }

    #[cfg(unix)]
    #[test]
    fn unrecognized_manual_engine_is_not_rejected_and_can_launch_standalone() -> Result<()> {
        use std::os::unix::fs::PermissionsExt;
        use std::sync::mpsc::channel;
        let root = env::temp_dir().join(format!("waygate-unknown-engine-{}", stamp()));
        let _stage = Stage(root.clone());
        fs::create_dir_all(root.join("assets"))?;
        fs::write(root.join("assets/menu.scene"), b"fixture")?;
        let exe = root.join("custom-light");
        fs::write(&exe, b"#!/bin/sh\nif [ \"$#\" != 0 ]; then exit 5; fi\ntouch launched-standalone\nexit 0\n")?;
        fs::set_permissions(&exe, fs::Permissions::from_mode(0o700))?;
        let mut lib = Library {
            root: root.clone(), assets: root.join("assets"),
            profiles: vec![Profile::default()], ..Default::default()
        };
        lib.import(&exe)?;
        assert!(lib.profile().light);
        assert!(lib.runtimes.registered[0].detection_warning.is_some());
        assert!(lib.inspect_selected_engine(true).is_err());
        for allow in [false, true] {
            let (tx, rx) = channel();
            let outcome = lib.launch(false, |event| {
                if matches!(event,LaunchStatus::EngineWarning(_) | LaunchStatus::EngineTrustWarning(_)) {
                    tx.send(if allow { SessionCommand::Continue } else { SessionCommand::Stop }).unwrap();
                }
            }, rx)?;
            assert_eq!(outcome, if allow { LaunchOutcome::Closed } else { LaunchOutcome::Cancelled });
            assert_eq!(root.join("launched-standalone").exists(), allow);
        }
        Ok(())
    }

    // Exercises the genuine Waygate engine negotiation/launch path with a
    // process fixture. The fixture is NOT a native policy implementation or
    // proof that signed developer credentials are accepted by ReCaver.
    #[cfg(unix)]
    #[test]
    fn aegis_negotiated_launch_policy_and_credential_isolation() -> Result<()> {
        use crate::security_policy::{self,RequestedProfile,SessionPolicy};
        use std::os::unix::fs::PermissionsExt;
        use std::sync::mpsc::channel;
        let root=env::temp_dir().join(format!("waygate-aegis-launch-{}",stamp()));
        let _stage=Stage(root.clone());
        fs::create_dir_all(root.join("assets"))?;
        fs::write(root.join("assets/menu.scene"),b"fixture")?;
        fs::write(root.join("assets/gamedata.gdata"),b"")?;
        let exe=root.join("ReCaver-nightly");
        fs::write(&exe, r#"#!/bin/sh
if [ "$1" = "--capabilities-json" ]; then
    capability=false
    [ -f "$(dirname "$0")/supports-aegis" ] && capability=true
    printf '%s\n' '{"rcsp":1,"variant":"nightly","explicitMods":true,"aegisPolicyV1":'"$capability"'}'
    exit 0
fi
printf '%s\n' "$@" > args
if env | grep -Fq fake-opaque-token-for-transport-isolation; then touch env-leaked; fi
printf '%s\n' 'RCSP/1 hello'
if [ -f "$(dirname "$0")/supports-aegis" ]; then
    printf '%s\n' 'RCSP/1 aegis-policy-v1 {"authorized":"protected","effective":"protected","capabilities":0}'
else
    # An unsupported engine cannot elevate the UI to AEGIS confirmed.
    printf '%s\n' 'RCSP/1 aegis-policy-v1 {"authorized":"developer","effective":"developer","capabilities":262143}'
fi
printf '%s\n' '[Renderer] Active backend vulkan' >&2
printf '%s\n' 'RCSP/1 ready'
[ "$(head -c 1)" = '?' ] || exit 1
printf '%s\n' 'RCSP/1 pong'
[ "$(head -c 1)" = Q ] || exit 1
"#)?;
        fs::set_permissions(&exe,fs::Permissions::from_mode(0o700))?;
        let mut lib=Library{root:root.clone(),assets:root.join("assets"),profiles:vec![Profile::default()],..Default::default()};
        lib.initialize_installation_folders()?;
        lib.register(&exe)?;
        let (id,_)=lib.launch_engine_identity(false)?;
        lib.remember_selected_engine(false,&id)?;
        const CREDENTIAL:&str="fake-opaque-token-for-transport-isolation";
        lib.store_developer_credential(CREDENTIAL)?;
        lib.profiles[0].launch_options.security.select(RequestedProfile::Developer);
        lib.profiles[0].launch_options.security.terminal_listen=true;
        lib.save()?;
        assert!(!fs::read_to_string(root.join("library.json"))?.contains(CREDENTIAL));
        for supported in [false,true] {
            if supported { fs::write(root.join("supports-aegis"),b"")?; }
            let mut policy_events=Vec::new();
            let (tx,rx)=channel();
            assert_eq!(lib.launch(false,|e| match e {
                LaunchStatus::SecurityPolicy(policy)=>policy_events.push(policy),
                LaunchStatus::Message(text) if text=="pong"=>{tx.send(SessionCommand::Stop).unwrap();},
                LaunchStatus::EngineTrustWarning(_) | LaunchStatus::EngineWarning(_) | LaunchStatus::NativeWarning(_) => {
                    panic!("Unexpected launch warning in isolated AEGIS fixture")
                }
                _=>{}
            },rx)?, LaunchOutcome::Closed);
            let args=fs::read_to_string(lib.dir().join("args"))?;
            let log=fs::read_to_string(lib.dir().join("engine.log"))?;
            assert!(!lib.dir().join("env-leaked").exists());
            for text in [&args,&log] { assert!(!text.contains(CREDENTIAL)); }
            if supported {
                assert!(args.contains("--aegis-policy\ndeveloper\n--aegis-diagnostics\n0\n--aegis-terminal-listen\n"));
                assert!(!args.contains("--no-console"));
                assert_eq!(policy_events, vec![SessionPolicy::Awaiting,SessionPolicy::Confirmed{
                    authorized:RequestedProfile::Protected,effective:RequestedProfile::Protected,mask:0}]);
            }else{
                assert!(!args.contains("--aegis-"));
                assert!(args.contains("--no-console"));
                assert_eq!(policy_events,vec![SessionPolicy::Unsupported]);
            }
        }
        let guard=fs::File::create(lib.dir().join("running.lock"))?;
        guard.try_lock()?;
        assert!(lib.remove_developer_credential().is_err());
        drop(guard);
        let original_profile=lib.dir();
        lib.backup()?;
        let backup=lib.backups()[0].clone();
        assert!(!backup.join("data").join(security_policy::CREDENTIAL_NAME).exists());
        lib.fork(Some(&backup),None)?;
        assert_eq!(lib.profile().launch_options.security.profile,RequestedProfile::Protected);
        assert!(!lib.dir().join("data").join(security_policy::CREDENTIAL_NAME).exists());
        lib.selected=0;
        lib.save()?;
        assert_eq!(lib.dir(),original_profile);
        lib.remove_developer_credential()?;
        assert_eq!(security_policy::credential_state(&original_profile),security_policy::CredentialState::Missing);
        Ok(())
    }

    #[test]
    fn migrated_appearance_keeps_solid_panels_without_disabling_motion() -> Result<()> {
        let old =
            r#"{"profiles":[],"selected":0,"assets":"","engines":["",""],"performance":true}"#;
        let mut library: Library = serde_json::from_str(old)?;
        assert!(library.solid_panels);
        assert!(!library.reduce_motion);
        library.reduce_motion = true;
        let saved = serde_json::to_string(&library)?;
        assert!(!saved.contains("performance"));
        let reopened: Library = serde_json::from_str(&saved)?;
        assert!(reopened.solid_panels);
        assert!(reopened.reduce_motion);
        Ok(())
    }

    #[test]
    fn legacy_does_not_require_a_desktop_manifest_binary() -> Result<()> {
        let root = Stage(std::env::temp_dir().join(format!("waygate-android-abi-{}", stamp())));
        let path = root.0.join("mods/example");
        let arm = path.join("libraries/arm64-v8a");
        fs::create_dir_all(&arm)?;
        fs::write(path.join("mod.toml"), "[mod]\nid='example'\n[entry]\nnative='desktop.so'\n")?;
        let mut ident = [0u8; 20];
        ident[..7].copy_from_slice(b"\x7fELF\x02\x01\x01");
        ident[16..20].copy_from_slice(&[3,0,183,0]);
        fs::write(arm.join("libandroid.so"), ident)?;
        let profile = Profile { mods:vec![path.clone()], ..Default::default() };
        assert!(legacy_instance_mods(&profile,&root.0).is_ok());
        fs::write(path.join("mod.toml"), "[mod]\nid='another-package'\n[entry]\nnative='desktop.so'\n")?;
        assert!(legacy_instance_mods(&profile,&root.0).is_err());
        assert!(validate_mod(&path,&mut std::collections::HashSet::new(),true).is_ok());
        assert!(validate_mod(&path,&mut std::collections::HashSet::new(),false).is_err());
        Ok(())
    }

    #[test]
    fn legacy_selection_persists_without_splitting_the_instance() -> Result<()> {
        let root = Stage(std::env::temp_dir().join(format!(
            "waygate-engine-selection-test-{}-{}", std::process::id(), stamp())));
        fs::create_dir(&root.0)?;
        let mut lib = Library {
            profiles: vec![Profile { title: "Vanilla".into(), ..Default::default() }],
            root: root.0.clone(),
            ..Default::default()
        };
        assert_eq!(lib.profile().engine_profile(), EngineProfile::Nightly);
        let shared = lib.dir().join("saves");
        fs::create_dir_all(&shared)?;
        fs::write(shared.join("slot.gplayer"), b"existing slot")?;
        let same_instance = lib.dir();
        lib.register_swordfare(crate::swordfare::Profile {
            package: "test.apkm".into(), assets: "assets".into(),
            resolution: Default::default(), presentation: Default::default(), edge_smoothing: false,
        })?;
        assert_eq!(lib.profiles.len(), 1);
        assert_eq!(lib.profile().engine_profile(), EngineProfile::Nightly);
        lib.profiles[0].choose_engine(EngineProfile::Legacy);
        lib.set_swordfare_resolution(crate::swordfare::Resolution::Sharp)?;
        lib.set_legacy_presentation(crate::swordfare::Presentation::Fullscreen)?;
        lib.set_legacy_edge_smoothing(true)?;
        let (_, controls) = std::sync::mpsc::channel();
        let denied = lib.launch(false, |_| {}, controls).unwrap_err();
        if crate::swordfare::available() {
            assert!(denied.to_string().contains("save warning"));
        } else {
            assert_eq!(denied.to_string(), crate::swordfare::unavailable_message());
        }
        assert!(!same_instance.join("legacy-runtime").exists());
        lib.backup()?;
        let backup = lib.backups().remove(0);
        assert_eq!(fs::read(backup.join("saves/slot.gplayer"))?, b"existing slot");
        for engine in EngineProfile::ALL {
            lib.profiles[0].choose_engine(engine);
            assert_eq!(lib.dir(), same_instance);
            lib.save()?;
            let saved: Library = serde_json::from_slice(&fs::read(root.0.join("library.json"))?)?;
            assert_eq!(saved.profile().engine_profile(), engine);
            assert_eq!(saved.profile().legacy_resolution(), crate::swordfare::Resolution::Sharp);
            assert_eq!(saved.profile().legacy_presentation(), crate::swordfare::Presentation::Fullscreen);
            assert!(saved.profile().legacy_edge_smoothing);
        }
        assert_eq!(fs::read(shared.join("slot.gplayer"))?, b"existing slot");
        Ok(())
    }

    #[test]
    fn kiwi_store_import_keeps_the_instance_and_enabled_order() -> Result<()> {
        use std::io::Write;
        let root = Stage(std::env::temp_dir().join(format!("waygate-kiwi-store-{}", stamp())));
        fs::create_dir(&root.0)?;
        let zip = root.0.join("store-fixture.zip");
        let options = zip::write::SimpleFileOptions::default();
        let mut writer = zip::ZipWriter::new(fs::File::create(&zip)?);
        for (path, data) in [
            ("properties.toml", b"[mod]\nid='root'\nversion='1'\n".as_slice()),
            ("resources/test.scene", b"primary"),
            ("mods/other/properties.toml", b"[mod]\nid='other'\nversion='1'\n"),
            ("mods/other/resources/test.scene", b"secondary"),
        ] {
            writer.start_file(path, options)?;
            writer.write_all(data)?;
        }
        writer.finish()?;
        let mut lib = Library { root: root.0.clone(), ..Default::default() };
        let mut item = crate::store::Listing::default();
        item.id = "root".into();
        item.name = "Kiwi fixture".into();
        item.version = "1".into();
        lib.import_package(&zip, Some(&item))?;
        let dir = lib.dir();
        let mods = legacy_instance_mods(lib.profile(), &dir)?;
        assert_eq!(mods.asset_roots(), lib.profile().mods);
        assert_eq!(mods.package_roots(), lib.profile().mods);
        lib.profiles[0].disabled.push(0);
        lib.profiles[0].choose_engine(EngineProfile::Legacy);
        let mods = legacy_instance_mods(lib.profile(), &dir)?;
        assert_eq!(mods.asset_roots(), &lib.profile().mods[1..]);
        assert_eq!(mods.package_roots(), &lib.profile().mods[1..]);
        fs::create_dir_all(dir.join("saves"))?;
        fs::write(dir.join("saves/slot.gplayer"), b"fixture")?;
        let mut update = item;
        update.version = "2".into();
        lib.import_package(&zip, Some(&update))?;
        assert_eq!(lib.profile().engine_profile(), EngineProfile::Legacy);
        assert_eq!(lib.profile().disabled, [0]);
        assert_eq!(fs::read(lib.dir().join("saves/slot.gplayer"))?, b"fixture");
        assert_eq!(fs::read(dir.join("saves/slot.gplayer"))?, b"fixture");
        Ok(())
    }

    #[test]
    fn old_profiles_keep_default_settings() -> Result<()> {
        let p: Profile = serde_json::from_str(r#"{"title":"Swordigo","mods":[],"light":false}"#)?;
        assert!(p.disabled.is_empty());
        assert_eq!(p.launch_options.target(), 60);
        Ok(())
    }
    #[test]
    fn packaged_update_retains_progress() -> Result<()> {
        let root = env::temp_dir().join(format!("waygate-update-{}", stamp()));
        let mut lib = Library {
            root: root.clone(),
            profiles: vec![Profile::default()],
            ..Default::default()
        };
        let package = root.join("source");
        let dir = package.join("mods/test");
        fs::create_dir_all(dir.join("data"))?;
        fs::write(dir.join("data/player.rd"), b"bundled")?;
        fs::write(
            dir.join("info.json"),
            r#"{"modId":"test","title":"Test","version":"1","desc":"Hello"}"#,
        )?;
        let mut item = crate::store::Listing::default();
        item.id = "test".into();
        item.version = "1".into();
        item.name = "Test".into();
        lib.import_package(&package, Some(&item))?;
        let old = lib.dir();
        fs::create_dir(old.join("saves"))?;
        fs::write(old.join("saves/one.gplayer"), b"local")?;
        fs::write(lib.profile().mods[0].join("data/player.rd"), b"inventory")?;
        item.version = "2".into();
        lib.import_package(&package, Some(&item))?;
        assert_ne!(old, lib.dir());
        assert_eq!(
            fs::read(lib.profile().mods[0].join("data/player.rd"))?,
            b"inventory"
        );
        assert_eq!(fs::read(lib.dir().join("saves/one.gplayer"))?, b"local");
        assert_eq!(fs::read(old.join("saves/one.gplayer"))?, b"local");
        fs::remove_dir_all(root)?;
        Ok(())
    }
    #[test]
    fn imports_and_backup() -> Result<()> {
        let root = env::temp_dir().join(format!("waygate-test-{}", stamp()));
        fs::create_dir(&root)?;
        let mut lib = Library {
            root: root.clone(),
            profiles: vec![Profile::default()],
            ..Default::default()
        };
        for file in ["source.apk", "source.zip", "unsafe.zip"] {
            let path = root.join(file);
            let mut zip = zip::ZipWriter::new(fs::File::create(&path)?);
            let name = if file == "unsafe.zip" {
                "../escape"
            } else {
                "assets/resources/only_custom_asset.scl"
            };
            zip.start_file(name, zip::write::SimpleFileOptions::default())?;
            zip.write_all(b"fixture")?;
            zip.finish()?;
            if file == "unsafe.zip" {
                assert!(lib.import(&path).is_err());
                assert!(!root.join("escape").exists())
            } else {
                lib.import(&path)?;
                assert_eq!(fs::read(lib.assets.join("only_custom_asset.scl"))?, b"fixture");
            }
        }
        let assets = lib.assets.clone();
        let vanilla = lib.dir();
        let moddir = root.join("example.mod");
        fs::create_dir(&moddir)?;
        fs::write(moddir.join("mod.toml"), "[mod]\nname = \"Example\"")?;
        lib.import(&moddir)?;
        assert_eq!(lib.assets, assets);
        assert_ne!(vanilla, lib.dir());
        let saves = lib.dir().join("saves");
        fs::create_dir(&saves)?;
        fs::write(saves.join("a.gplayer"), b"save")?;
        let data = lib.profile().mods[0].join("data");
        fs::create_dir(&data)?;
        fs::write(data.join("a.rd"), b"inventory")?;
        lib.backup()?;
        let backup = fs::read_dir(lib.dir())?
            .flatten()
            .find(|e| e.file_name().to_string_lossy().starts_with("backup-"))
            .unwrap()
            .path();
        assert_eq!(fs::read(backup.join("mod-0/a.rd"))?, b"inventory");
        assert_eq!(fs::read(backup.join("saves/a.gplayer"))?, b"save");
        fs::write(data.join("a.rd"), b"current inventory")?;
        fs::write(saves.join("a.gplayer"), b"current save")?;
        lib.fork(Some(&backup), None)?;
        assert_eq!(fs::read(lib.dir().join("saves/a.gplayer"))?, b"save");
        assert_eq!(
            fs::read(lib.profile().mods[0].join("data/a.rd"))?,
            b"inventory"
        );
        assert_eq!(fs::read(saves.join("a.gplayer"))?, b"current save");
        assert_eq!(fs::read(data.join("a.rd"))?, b"current inventory");
        fs::remove_dir_all(root)?;
        Ok(())
    }
}
