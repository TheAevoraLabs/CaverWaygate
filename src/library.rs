// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

use serde::{Deserialize, Serialize};
use std::{
    env, fs,
    io::{self, BufRead, BufReader, Read, Write},
    path::{Path, PathBuf},
    process::{Command, Stdio},
};
pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;
#[derive(Serialize, Deserialize, Clone, Default)]
pub struct Profile {
    pub title: String,
    pub mods: Vec<PathBuf>,
    pub light: bool,
    #[serde(default)]
    pub disabled: Vec<usize>,
    #[serde(default)]
    pub vulkan: bool,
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
}
#[derive(Serialize, Deserialize, Clone, Default)]
pub struct Library {
    pub profiles: Vec<Profile>,
    pub selected: usize,
    pub assets: PathBuf,
    pub engines: [PathBuf; 2],
    pub performance: bool,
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
fn validate_mod(dir: &Path, ids: &mut std::collections::HashSet<String>) -> Result<()> {
    if dir.join("classes.dex").exists() {
        return Err("Android package requires a desktop port".into());
    }
    let m = manifest(dir)?;
    if let Some(id) = m.meta.id.or(m.root.id) {
        if !ids.insert(id.clone()) {
            return Err(format!("Duplicate mod ID: {id}").into());
        }
    }
    if let Some(relative) = m.entry.native {
        let path = dir.join(relative).canonicalize()?;
        if !path.starts_with(dir.canonicalize()?) {
            return Err("Native entry outside mod directory".into());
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
    [
        p.to_owned(),
        p.join("resources"),
        p.join("assets/resources"),
    ]
    .into_iter()
    .find(|d| d.join("menu.scene").is_file() && d.join("gamedata.gdata").is_file())
}
fn unpack(file: &Path, dst: &Path) -> Result<()> {
    let mut archive = zip::ZipArchive::new(fs::File::open(file)?)?;
    let mut remaining = 4u64 << 30;
    if archive.len() > 100000 {
        return Err("Too many files".into());
    }
    fs::create_dir(dst)?;
    for i in 0..archive.len() {
        let entry = archive.by_index(i)?;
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
        let n = io::copy(&mut entry.take(remaining + 1), &mut f)?;
        remaining = remaining.checked_sub(n).ok_or("Archive exceeds 4 GiB")?;
    }
    Ok(())
}
impl Library {
    pub fn open() -> Result<Self> {
        let dirs = directories::ProjectDirs::from("org", "Aevora", "CaverWaygate")
            .ok_or("No home directory")?;
        let root = dirs.data_local_dir().to_owned();
        fs::create_dir_all(&root)?;
        let file = root.join("library.json");
        let mut lib: Self = if file.exists() {
            serde_json::from_slice(&fs::read(file)?)?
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
        if lib.selected >= lib.profiles.len() {
            return Err("Invalid profile index".into());
        }
        let mut roots = vec![
            env::current_exe()?.parent().unwrap().to_owned(),
            dirs.data_local_dir().parent().unwrap().join("recaver"),
        ];
        if let Some(dir) = env::var_os("RECAVER_HOME") {
            roots.insert(0, dir.into())
        }
        for dir in roots {
            for (i, n) in ["nightly", "light"].iter().enumerate() {
                let exe = dir.join(format!("ReCaver-{n}{}", env::consts::EXE_SUFFIX));
                if !lib.engines[i].is_file() && exe.is_file() {
                    lib.engines[i] = exe.canonicalize()?;
                }
            }
            if lib.assets.as_os_str().is_empty() {
                if let Some(a) = resources(&dir) {
                    lib.assets = a.canonicalize()?
                }
            }
        }
        Ok(lib)
    }
    pub fn save(&self) -> Result<()> {
        let tmp = self.root.join("library.tmp");
        fs::write(&tmp, serde_json::to_vec_pretty(self)?)?;
        fs::rename(tmp, self.root.join("library.json"))?;
        Ok(())
    }
    pub fn dir(&self) -> PathBuf {
        self.root.join(format!("profile-{}", self.selected))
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
        if let Some(m) = extra {
            if profile.mods.iter().any(|p| p.file_name() == m.file_name()) {
                return Err("Mod already installed".into());
            }
            profile.mods.push(m);
        }
        let next = self.profiles.len();
        let dest = self.root.join(format!("profile-{next}"));
        if dest.exists() {
            return Err("Profile directory already exists".into());
        }
        let stage = self.root.join(format!("copy-{}", stamp()));
        fs::create_dir(&stage)?;
        fs::create_dir(stage.join("mods"))?;
        if let Some(b) = backup {
            copy_dir(&b.join("saves"), &stage.join("saves"))?;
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
        self.profiles.push(profile);
        self.selected = next;
        self.save()
    }
    pub fn backup(&self) -> Result<()> {
        let d = self.dir();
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
        self.import_package(path, None)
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
        if listing.is_none()
            && p.is_file()
            && matches!(name.as_str(), "ReCaver-nightly" | "ReCaver-light")
        {
            self.engines[name.ends_with("light") as usize] = p;
            return self.save();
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
            self.assets = resources(&p).ok_or("Expected resources or a mod manifest")?;
            if let Some(stage) = extracted.take() {
                let relative = self.assets.strip_prefix(&stage.0)?.to_owned();
                let installed = self.root.join(format!("assets-{}", stamp()));
                fs::rename(&stage.0, &installed)?;
                self.assets = installed.join(relative);
            }
            return self.save();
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
        let dest = self.root.join(format!("profile-{next}"));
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
            if let Err(e) = validate_mod(&target, &mut ids) {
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
                let old = self.root.join(format!("profile-{index}"));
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
                profile.vulkan = previous.vulkan;
            }
        }
        fs::rename(&stage.0, &dest)?;
        self.profiles.push(profile);
        self.selected = next;
        self.save()
    }
    pub fn launch(
        &self,
        smoke: bool,
        mut status: impl FnMut(String),
        stop: std::sync::mpsc::Receiver<()>,
    ) -> Result<()> {
        let profile = self.profile();
        let exe = &self.engines[profile.light as usize];
        if !exe.is_file() {
            return Err("Drop the selected runtime into Waygate first".into());
        }
        let cap = Command::new(exe).arg("--capabilities-json").output()?;
        let info: serde_json::Value =
            serde_json::from_slice(&cap.stdout).map_err(|_| "Engine lacks session support")?;
        if info["variant"] != if profile.light { "light" } else { "nightly" }
            || !cap.status.success()
            || info["rcsp"] != 1
            || info["explicitMods"] != true
        {
            return Err("Incompatible engine".into());
        }
        let d = self.dir();
        if self.assets.as_os_str().is_empty() {
            return Err("Import game assets first".into());
        }
        let assets = resources(&self.assets).ok_or("Import game assets first")?;
        let mut cmd = Command::new(exe);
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
        cmd.current_dir(&d).arg("--assets").arg(assets).args([
            "--strict-mods",
            "--rcsp-stdio-v1",
            "--no-console",
        ]);
        if profile.vulkan && !profile.light && !smoke {
            cmd.args(["--backend", "vulkan"]);
        }
        let mut ids = std::collections::HashSet::new();
        for (index, m) in profile.mods.iter().enumerate() {
            if profile.disabled.contains(&index) {
                continue;
            }
            if !m.is_dir() {
                return Err("Missing mod".into());
            }
            validate_mod(m, &mut ids)?;
            cmd.arg("--mod-path").arg(m);
        }
        if smoke {
            if !profile.light {
                cmd.args(["--backend", "vulkan"]);
            }
            cmd.args(["--window", "480x320", "--frames", "600"]);
        }
        let mut game = cmd
            .stderr(fs::File::create(d.join("engine.log"))?)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()?;
        let mut input = game.stdin.take().unwrap();
        let stdout = game.stdout.take().unwrap();
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            for line in BufReader::new(stdout).lines().map_while(|x| x.ok()) {
                if let Some(event) = line.strip_prefix("RCSP/1 ") {
                    let _ = tx.send(event.to_owned());
                }
            }
        });
        let mut pong = false;
        let mut next_ping = std::time::Instant::now() + std::time::Duration::from_secs(5);
        loop {
            while let Ok(event) = rx.try_recv() {
                match event.as_str() {
                    "ready" => {
                        let _ = input.write_all(b"?");
                    }
                    "pong" => {
                        pong = true;
                        if smoke {
                            let _ = input.write_all(b"Q");
                        }
                    }
                    _ => {}
                }
                status(event);
            }
            if pong && !smoke && std::time::Instant::now() >= next_ping {
                let _ = input.write_all(b"?");
                next_ping = std::time::Instant::now() + std::time::Duration::from_secs(5);
            }
            if stop.try_recv().is_ok() {
                let _ = input.write_all(b"Q");
            }
            if let Some(code) = game.try_wait()? {
                if !code.success() || !pong {
                    return Err(format!("Session ended ({code}). Check engine.log").into());
                }
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(30));
        }
        Ok(())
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
        validate_mod(&root, &mut ids)?;
        assert!(validate_mod(&root, &mut ids).is_err());
        fs::write(
            root.join("properties.toml"),
            "[entry]\nnative='foreign.bin'",
        )?;
        fs::remove_file(root.join("mod.toml"))?;
        fs::write(root.join("foreign.bin"), b"invalid")?;
        assert!(validate_mod(&root, &mut ids).is_err());
        fs::remove_dir_all(root)?;
        Ok(())
    }

    #[test]
    fn old_profiles_keep_default_settings() -> Result<()> {
        let p: Profile = serde_json::from_str(r#"{"title":"Swordigo","mods":[],"light":false}"#)?;
        assert!(p.disabled.is_empty() && !p.vulkan);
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
            for name in [
                "assets/resources/menu.scene",
                "assets/resources/gamedata.gdata",
            ] {
                zip.start_file(
                    if file == "unsafe.zip" {
                        "../escape"
                    } else {
                        name
                    },
                    zip::write::SimpleFileOptions::default(),
                )?;
                zip.write_all(b"fixture")?;
                if file == "unsafe.zip" {
                    break;
                }
            }
            zip.finish()?;
            if file == "unsafe.zip" {
                assert!(lib.import(&path).is_err());
                assert!(!root.join("escape").exists())
            } else {
                lib.import(&path)?;
                assert!(lib.assets.join("menu.scene").exists())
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
