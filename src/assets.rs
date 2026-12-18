// SPDX-License-Identifier: GPL-3.0-only
use crate::library::{Library, Result, stamp};
use std::{
    collections::HashSet,
    fs::{self, File},
    io::{self, Read},
    path::{Path, PathBuf},
};

// Names common to the original 1.0 and 1.1 APKs and the desktop reference.
pub(crate) const BASELINE: &str = include_str!("../assets/vanilla-files.txt");
pub(crate) const MUSIC: &[&str] = &[
    "1_boss23",
    "1_dung73",
    "1_hero2",
    "1_plaintest2",
    "2cave2",
    "gameover",
    "heartbeat",
    "momentofwonder",
    "squire_new2",
];

fn present(p: &Path) -> bool {
    p.symlink_metadata()
        .is_ok_and(|m| m.is_file() && m.len() > 0)
}

pub fn validate(resources: &Path) -> Result<()> {
    if resources.as_os_str().is_empty() {
        return Err("Select Swordigo resources".into());
    }
    for name in BASELINE.lines() {
        if !present(&resources.join(name)) {
            return Err(format!("Missing or empty Swordigo resource: {name}").into());
        }
    }
    for track in MUSIC {
        if !["music", "../music", "."].iter().any(|d| {
            ["mp3", "ogg"]
                .iter()
                .any(|ext| present(&resources.join(d).join(format!("{track}.{ext}"))))
        }) {
            return Err(format!("Missing Swordigo music: {track}.mp3").into());
        }
    }
    Ok(())
}

struct Pending(PathBuf, bool);
impl Drop for Pending {
    fn drop(&mut self) {
        if !self.1 {
            let _ = fs::remove_dir_all(&self.0);
        }
    }
}

pub(crate) fn safe_path(name: &str) -> Result<()> {
    if name.len() > 512
        || name.contains(['\\', ':', '\0', '*', '?', '"', '<', '>', '|'])
        || name.trim_end_matches('/').split('/').any(|part| {
            let stem = part.split('.').next().unwrap().trim().to_ascii_uppercase();
            part.is_empty()
                || part.ends_with(['.', ' '])
                || part.chars().any(char::is_control)
                || matches!(
                    stem.as_str(),
                    "CON" | "PRN" | "AUX" | "NUL" | "CONIN$" | "CONOUT$"
                )
                || ((stem.starts_with("COM") || stem.starts_with("LPT"))
                    && stem.chars().count() == 4
                    && stem.ends_with([
                        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '¹', '²', '³',
                    ]))
        })
    {
        return Err(format!("Unsafe archive path: {name}").into());
    }
    Ok(())
}

struct Extraction<'a> {
    stage: &'a Path,
    files: HashSet<String>,
    remaining: u64,
    entries: usize,
    progress: &'a dyn Fn(usize),
}
impl Extraction<'_> {
    fn read(&mut self, path: &Path, bundle: bool) -> Result<()> {
        let mut zip = zip::ZipArchive::new(File::open(path)?)?;
        self.entries = self
            .entries
            .checked_sub(zip.len())
            .ok_or("Too many archive entries")?;
        let mut parts = Vec::new();
        for i in 0..zip.len() {
            let mut file = zip.by_index(i)?;
            let name = file.name().to_owned();
            safe_path(&name)?;
            if file.is_symlink() || file.enclosed_name().is_none() {
                return Err("Archive contains a link or invalid path".into());
            }
            if file.is_dir() {
                continue;
            }
            let nested = bundle && name.to_ascii_lowercase().ends_with(".apk");
            let dest = if nested {
                if parts.len() >= 64 {
                    return Err("Too many APK splits".into());
                }
                let tmp = self.stage.join(format!("part-{i}.apk"));
                parts.push(tmp.clone());
                tmp
            } else {
                let rel = if let Some(r) = name
                    .strip_prefix("assets/resources/")
                    .or_else(|| name.strip_prefix("resources/"))
                {
                    format!("resources/{r}")
                } else if let Some(m) = name
                    .strip_prefix("res/raw/music_")
                    .or_else(|| name.strip_prefix("assets/music/"))
                    .or_else(|| name.strip_prefix("music/"))
                {
                    if m.contains('/') || !m.ends_with(".mp3") {
                        continue;
                    }
                    format!("music/{}", m.replace('-', "_"))
                } else {
                    continue;
                };
                safe_path(&rel)?;
                if !self.files.insert(rel.to_lowercase()) {
                    return Err(format!("Conflicting APK resources: {rel}").into());
                }
                self.stage.join(rel)
            };
            let size = file.size();
            if size > 256 << 20 || size > self.remaining {
                return Err("APK extraction limit exceeded".into());
            }
            fs::create_dir_all(dest.parent().unwrap())?;
            let mut out = File::create_new(&dest)?;
            if io::copy(&mut file.by_ref().take(size + 1), &mut out)? != size {
                return Err("Invalid APK entry size".into());
            }
            self.remaining -= size;
            (self.progress)(self.files.len());
        }
        // APK names differ between Play bundles and XAPK exporters. Select by
        // resource paths, independent of split ordering. Reject ambiguous bases.
        for part in parts {
            self.read(&part, false)?;
            fs::remove_file(part)?;
        }
        Ok(())
    }
}

impl Library {
    pub fn import_progress(&mut self, path: &Path, progress: &dyn Fn(usize)) -> Result<()> {
        let ext = path
            .extension()
            .unwrap_or_default()
            .to_string_lossy()
            .to_ascii_lowercase();
        if !path.is_file() || !matches!(ext.as_str(), "apk" | "apks" | "xapk") {
            return self.import_package(path, None);
        }
        let shared = self.root.join("assets");
        fs::create_dir_all(&shared)?;
        let dir = shared.join(format!("vanilla-{}", stamp()));
        fs::create_dir(&dir)?;
        let mut pending = Pending(dir, false);
        Extraction {
            stage: &pending.0,
            files: HashSet::new(),
            remaining: 1 << 30,
            entries: 50000,
            progress,
        }
        .read(path, ext != "apk")?;
        let resources = pending.0.join("resources");
        validate(&resources)?;
        let previous = std::mem::replace(&mut self.assets, resources);
        if let Err(err) = self.save() {
            self.assets = previous;
            return Err(err);
        }
        pending.1 = true;
        Ok(())
    }
}
