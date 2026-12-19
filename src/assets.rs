// SPDX-License-Identifier: GPL-3.0-only
use crate::library::{Library, Result, stamp};
use std::{
    collections::HashSet,
    fs::{self, File},
    io::{self, Read},
    path::{Path, PathBuf},
};

// The supplied game version or mod controls which assets are present.
pub fn validate(resources: &Path) -> Result<()> {
    if resources.as_os_str().is_empty() || !resources.is_dir() {
        return Err("Select a Swordigo resources directory".into());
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
            matches!(part, "" | "." | "..")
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
                    let Some((track, ext)) = m.rsplit_once('.') else {
                        continue;
                    };
                    let ext = ext.to_ascii_lowercase();
                    if track.contains('/') || !matches!(ext.as_str(), "mp3" | "ogg") {
                        continue;
                    }
                    format!("music/{}.{ext}", track.replace('-', "_"))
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
    pub(crate) fn import_legacy_stock(&self, path: &Path) -> Result<()> {
        // Cache only the verified guest engine, never a second asset tree.
        crate::swordfare::install_stock_engine(path, &self.legacy_engine_path())
    }

    pub fn import_progress(&mut self, path: &Path, progress: &dyn Fn(usize)) -> Result<&'static str> {
        let ext = path
            .extension()
            .unwrap_or_default()
            .to_string_lossy()
            .to_ascii_lowercase();
        if path.is_file() && ext == "so" {
            self.import_legacy_stock(path)?;
            return Ok("Legacy engine saved");
        }
        if !path.is_file() || !matches!(ext.as_str(), "apk" | "apks" | "xapk" | "apkm") {
            let previous = self.assets.clone();
            self.import_package(path, None)?;
            if path.is_file() && ext == "zip" && self.assets != previous
                && crate::swordfare::available() && self.legacy_engine().is_none()
            {
                return Ok("Assets imported. For Legacy, import the stock ARM64 libswordigo.so separately.");
            }
            return Ok("Import complete");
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
        if !pending.0.join("resources").is_dir() && !pending.0.join("music").is_dir() {
            return Err("No Swordigo assets found in this archive".into());
        }
        let resources = pending.0.join("resources");
        fs::create_dir_all(&resources)?;
        let previous = std::mem::replace(&mut self.assets, resources);
        if let Err(err) = self.save() {
            self.assets = previous;
            return Err(err);
        }
        pending.1 = true;
        // A normal asset import also remembers the original ARM64 engine
        // when it matches the known stock build. Other APKs remain valid
        // asset sources for ReCaver without replacing an existing engine.
        let mut engine_available = self.legacy_engine().is_some();
        if crate::swordfare::available() && !engine_available {
            engine_available = self.import_legacy_stock(path).is_ok();
        }
        if !crate::swordfare::available() {
            Ok("Assets imported")
        } else if engine_available {
            Ok("Assets imported · Legacy engine available")
        } else {
            Ok("Assets imported. For Legacy, import the stock ARM64 libswordigo.so separately.")
        }
    }
}
