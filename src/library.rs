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
    pub fn backup(&self) -> Result<()> {
        let d = self.dir();
        let guard = fs::File::create(d.join("running.lock"))?;
        guard.try_lock()?;
        let target = d.join(format!("backup-{}", stamp()));
        fs::create_dir(&target)?;
        copy_dir(&d.join("saves"), &target.join("saves"))?;
        for (i, m) in self.profile().mods.iter().enumerate() {
            let data = m.join("data");
            if data.is_dir() {
                copy_dir(&data, &target.join(format!("mod-{i}")))?;
            }
        }
        Ok(())
    }
    pub fn import(&mut self, path: &Path) -> Result<()> {
        let mut p = path.canonicalize()?;
        let name = if p.is_dir() {
            p.file_name()
        } else {
            p.file_stem()
        }
        .unwrap_or_default()
        .to_string_lossy()
        .into_owned();
        if name.is_empty() || name == "." || name == ".." {
            return Err("Invalid import name".into());
        }
        if p.is_file() && matches!(name.as_str(), "ReCaver-nightly" | "ReCaver-light") {
            self.engines[name.ends_with("light") as usize] = p;
            return self.save();
        }
        if p.is_file() {
            let stage = self.root.join(format!("import-{}", stamp()));
            unpack(&p, &stage)?;
            p = stage;
            if let Ok(mut list) = fs::read_dir(&p) {
                if let (Some(Ok(e)), None) = (list.next(), list.next()) {
                    if e.path().is_dir() {
                        p = e.path()
                    }
                }
            }
        }
        if p.join("mod.toml").is_file() || p.join("mod.json").is_file() {
            let dst = self
                .root
                .join(format!("profile-{}", self.profiles.len()))
                .join("mods");
            fs::create_dir_all(&dst)?;
            let target = dst.join(&name);
            if target.starts_with(&p) {
                return Err("Recursive mod import".into());
            }
            copy_dir(&p, &target)?;
            self.selected = self.profiles.len();
            self.profiles.push(Profile {
                title: fs::read_to_string(p.join("mod.toml"))
                    .ok()
                    .and_then(|s| {
                        s.lines().find_map(|line| {
                            let (k, v) = line.split_once('=')?;
                            (k.trim() == "name").then(|| v.trim().trim_matches('"').to_owned())
                        })
                    })
                    .unwrap_or(name),
                mods: vec![target],
                light: false,
            });
        } else {
            self.assets =
                resources(&p).ok_or("Expected resources, mod manifest or ReCaver binary")?
        }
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
        for m in &profile.mods {
            if !m.is_dir() {
                return Err("Missing mod".into());
            }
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
fn stamp() -> u128 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos()
}

#[cfg(test)]
mod tests {
    use super::*;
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
        fs::remove_dir_all(root)?;
        Ok(())
    }
}
