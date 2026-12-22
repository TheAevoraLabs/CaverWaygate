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

struct TemporaryStock(PathBuf);
impl Drop for TemporaryStock {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.0);
    }
}

fn check_space(root: &Path, size: u64) -> Result<()> {
    #[cfg(unix)]
    let available = {
        use std::os::unix::ffi::OsStrExt;
        let path = std::ffi::CString::new(root.as_os_str().as_bytes())?;
        let mut stats = std::mem::MaybeUninit::<libc::statvfs>::uninit();
        // statvfs fills the entire structure on success.
        if unsafe { libc::statvfs(path.as_ptr(), stats.as_mut_ptr()) } != 0 {
            return Err(io::Error::last_os_error().into());
        }
        let stats = unsafe { stats.assume_init() };
        (stats.f_bavail as u64).saturating_mul(stats.f_frsize as u64)
    };
    #[cfg(windows)]
    let available = {
        use std::{os::windows::ffi::OsStrExt, ptr::null_mut};
        unsafe extern "system" {
            fn GetDiskFreeSpaceExW(
                dir: *const u16,
                available: *mut u64,
                total: *mut u64,
                free: *mut u64,
            ) -> i32;
        }
        let dir: Vec<u16> = root.as_os_str().encode_wide().chain([0]).collect();
        let mut free = 0;
        if unsafe { GetDiskFreeSpaceExW(dir.as_ptr(), &mut free, null_mut(), null_mut()) } == 0 {
            return Err(io::Error::last_os_error().into());
        }
        free
    };
    if available < size.saturating_add(16 << 20) {
        return Err("Insufficient free space for asset staging".into());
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
        || name
            .strip_suffix('/')
            .unwrap_or(name)
            .split('/')
            .any(|part| {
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

pub(crate) fn startup(root: &Path) -> Result<()> {
    let path = root.join("menu.scene");
    let mut f = File::open(&path).map_err(|e| format!("Cannot open {}: {e}", path.display()))?;
    if !f.metadata()?.is_file() || f.read(&mut [0])? != 1 {
        return Err("Startup scene is empty or invalid".into());
    }
    Ok(())
}

pub(crate) fn import_summary(root: &Path) -> &'static str {
    match (startup(root).is_err(), !root.join("gamedata.gdata").is_file()) {
        (true, true) => "Partial assets selected. Missing menu.scene and gamedata.gdata.",
        (true, false) => "Partial assets selected. Missing menu.scene.",
        (false, true) => "Partial assets selected. Missing gamedata.gdata.",
        (false, false) => "Existing resources registered.",
    }
}

fn digest(path: &Path) -> Result<String> {
    use sha2::{Digest, Sha256};
    let mut hash = Sha256::new();
    io::copy(&mut File::open(path)?, &mut hash)?;
    Ok(format!("{:x}", hash.finalize()))
}

fn destination(name: &str) -> Option<String> {
    let anchored = format!("/{name}");
    use crate::archive_helpers::{normalize_resource_candidate, normalize_soundtrack_candidate};
    for marker in ["/resources/", "/res/raw/music_", "/music/"] {
        if let Some(i) = anchored.find(marker) {
            let candidate = &anchored[i + 1..];
            return normalize_resource_candidate(candidate)
                .or_else(|| normalize_soundtrack_candidate(candidate));
        }
    }
    None
}

// Preserve the existing mod route even when a mod bundles its own resources.
fn game_archive(path: &Path) -> Result<bool> {
    let mut file = File::open(path)?;
    let mut magic = [0; 4];
    if file.read(&mut magic)? != 4 || magic != *b"PK\x03\x04" {
        return Ok(false);
    }
    let zip = crate::zip_guard::open(file, 50000)?;
    let mut game = false;
    let mut info = false;
    for name in zip.file_names() {
        let leaf = name.rsplit('/').next().unwrap_or("");
        if matches!(leaf, "mod.toml" | "properties.toml" | "mod.json") || name.starts_with("mods/")
        {
            return Ok(false);
        }
        info |= leaf == "info.json";
        game |= leaf == "AndroidManifest.xml" || leaf.to_ascii_lowercase().ends_with(".apk");
    }
    Ok(game || !info || zip.file_names().any(|name| destination(name).is_some()))
}

fn memory_budget() -> u64 {
    // Unknown memory pressure defaults to disk.
    #[cfg(target_os = "linux")]
    if let Ok(info) = fs::read_to_string("/proc/meminfo") {
        if let Some(kb) = info.lines().find_map(|s| {
            s.strip_prefix("MemAvailable:")?
                .split_whitespace()
                .next()?
                .parse::<u64>()
                .ok()
        }) {
            return (kb * 16).min(64 << 20);
        }
    }
    #[cfg(windows)]
    {
        #[repr(C)]
        struct Status {
            size: u32,
            load: u32,
            total: u64,
            available: u64,
            rest: [u64; 5],
        }
        unsafe extern "system" {
            fn GlobalMemoryStatusEx(status: *mut Status) -> i32;
        }
        let mut s = Status {
            size: std::mem::size_of::<Status>() as u32,
            load: 0,
            total: 0,
            available: 0,
            rest: [0; 5],
        };
        if unsafe { GlobalMemoryStatusEx(&mut s) } != 0 {
            return (s.available / 64).min(64 << 20);
        }
    }
    0
}

struct Extraction<'a> {
    stage: &'a Path,
    files: HashSet<String>,
    hashes: std::collections::BTreeMap<String, String>,
    remaining: u64,
    entries: usize,
    containers: usize,
    identity: Option<String>,
    version: Option<String>,
    code: Option<String>,
    stock: bool,
    inventory: Vec<serde_json::Value>,
    progress: &'a dyn Fn(usize, u64, &str, bool),
    output_bytes: u64,
}
impl Extraction<'_> {
    fn read(
        &mut self,
        source: &mut dyn SeekRead,
        depth: usize,
        memory: u64,
        parent: Option<usize>,
    ) -> Result<()> {
        if depth > 6 || self.containers >= 128 {
            return Err("Archive nesting or container limit exceeded".into());
        }
        let container = self.containers;
        self.containers += 1;
        let mut zip = crate::zip_guard::open(source, self.entries)?;
        self.entries = self
            .entries
            .checked_sub(zip.len())
            .ok_or("Too many archive entries")?;
        for i in 0..zip.len() {
            let mut file = zip.by_index(i)?;
            let name = file.name().to_owned();
            safe_path(&name)?;
            if file.is_symlink() || file.enclosed_name().is_none() {
                return Err("Invalid archive entry".into());
            }
            if file.is_dir() {
                continue;
            }
            let size = file.size();
            let entry_id = self.inventory.len();
            self.inventory.push(serde_json::json!({"container":container,"parentEntry":parent,"name":name,"size":size,"compressed":file.compressed_size()}));
            if matches!(name.as_str(), "manifest.json" | "info.json") {
                if size > 1 << 20 {
                    return Err("Excessive package metadata".into());
                }
                self.remaining = self
                    .remaining
                    .checked_sub(size)
                    .ok_or("Metadata limit exceeded")?;
                let mut text = String::new();
                if file.take(size + 1).read_to_string(&mut text)? as u64 != size {
                    return Err("Invalid package metadata length".into());
                }
                {
                    let meta = crate::archive_helpers::parse_package_metadata_json(&text)?;
                    self.inventory[entry_id]["metadata"] = serde_json::json!({"package":meta.package_name,"version":meta.version,"versionCode":meta.version_code,"splits":meta.split_names});
                    for (slot, next) in [
                        (&mut self.identity, meta.package_name),
                        (&mut self.version, meta.version),
                        (&mut self.code, meta.version_code),
                    ] {
                        if let Some(value) = next {
                            if slot.as_ref().is_some_and(|old| *old != value) {
                                return Err("Conflicting package identity or version".into());
                            }
                            *slot = Some(value);
                        }
                    }
                }
                continue;
            }
            let rel = destination(&name);
            let mut head = [0; 4];
            let count = size.min(4) as usize;
            file.read_exact(&mut head[..count])?;
            let nested = rel.is_none() && head == *b"PK\x03\x04";
            let stock = name == "lib/arm64-v8a/libswordigo.so"
                && head == *b"\x7fELF"
                && !self.stock
                && crate::swordfare::available();
            if !nested && rel.is_none() && !stock {
                continue;
            }
            if size > 512 << 20 || size > self.remaining {
                return Err("Archive extraction limit exceeded".into());
            }
            self.remaining -= size;
            let mut stream = io::Cursor::new(&head[..count]).chain(file).take(size + 1);
            if nested && size <= memory {
                let mut bytes = Vec::new();
                bytes.try_reserve_exact(size as usize + 1)?;
                if stream.read_to_end(&mut bytes)? as u64 != size {
                    return Err("Invalid nested archive size".into());
                }
                self.read(
                    &mut io::Cursor::new(bytes),
                    depth + 1,
                    memory - size,
                    Some(entry_id),
                )?;
                continue;
            }
            check_space(self.stage, size)?;
            let dest = if stock {
                self.stage.join("stock.so")
            } else if let Some(ref path) = rel {
                safe_path(path)?;
                if !self.files.insert(path.to_lowercase()) {
                    return Err(format!("Conflicting resources: {path}").into());
                }
                self.stage.join(path)
            } else {
                self.stage.join(format!("nested-{}.tmp", self.containers))
            };
            fs::create_dir_all(dest.parent().unwrap())?;
            let mut out = File::create_new(&dest)?;
            if io::copy(&mut stream, &mut out)? != size {
                return Err("Invalid archive entry size".into());
            }
            out.sync_all()?;
            drop(out);
            if stock {
                self.stock = true;
                continue;
            }
            if let Some(path) = rel {
                self.output_bytes += size;
                (self.progress)(self.files.len(), self.output_bytes, &path, false);
                self.hashes.insert(path, digest(&dest)?);
            } else {
                self.read(&mut File::open(&dest)?, depth + 1, memory, Some(entry_id))?;
                fs::remove_file(dest)?;
            }
        }
        Ok(())
    }
}
trait SeekRead: Read + io::Seek {}
impl<T: Read + io::Seek> SeekRead for T {}

impl Library {
    pub fn verify_assets(&self) -> Result<String> {
        validate(&self.assets)?;
        let missing = match (startup(&self.assets).is_err(), !self.assets.join("gamedata.gdata").is_file()) {
            (true, true) => " · Missing menu.scene and gamedata.gdata",
            (true, false) => " · Missing menu.scene",
            (false, true) => " · Missing gamedata.gdata",
            (false, false) => "",
        };
        let parent = self.assets.parent().ok_or("Invalid asset root")?;
        let manifest = parent.join("waygate-integrity-v1.json");
        if !manifest.try_exists()? {
            if parent.join("waygate-archive-v1.json").try_exists()? {
                return Err("Missing managed integrity manifest".into());
            }
            return Ok(format!("Manual resources: no integrity manifest available{missing}"));
        }
        let hashes: std::collections::BTreeMap<String, String> =
            serde_json::from_reader(File::open(manifest)?.take(32 << 20))?;
        let canonical = parent.canonicalize()?;
        for (name, expected) in &hashes {
            safe_path(name)?;
            if !(name.starts_with("resources/") || name.starts_with("music/"))
                || parent.join(name).canonicalize()? != canonical.join(name)
                || digest(&parent.join(name))? != *expected
            {
                return Err(format!("Asset integrity check failed: {name}").into());
            }
        }
        Ok(format!("Verified {} files{missing}", hashes.len()))
    }
    pub fn register_assets(&mut self, path: &Path) -> Result<()> {
        for root in [path.join("assets/resources"), path.join("resources"), path.to_owned()] {
            if root.is_dir() {
                return self.activate_assets(root.canonicalize()?);
            }
        }
        Err("Select an existing resources directory".into())
    }
    pub fn remove_stale_assets(&mut self) -> Result<()> {
        if self.assets.as_os_str().is_empty() || self.assets.try_exists()? {
            return Err("Registration is not missing".into());
        }
        self.activate_assets(PathBuf::new())
    }
    pub(crate) fn import_legacy_stock(&self, path: &Path) -> Result<()> {
        // Cache only the verified guest engine, never a second asset tree.
        crate::swordfare::install_stock_engine(path, &self.legacy_engine_path())
    }

    pub fn import_progress(
        &mut self,
        path: &Path,
        progress: &dyn Fn(usize),
    ) -> Result<&'static str> {
        self.import_detailed(path, &|files, _, _, validating| {
            if !validating {
                progress(files);
            }
        })
    }

    pub(crate) fn import_detailed(
        &mut self,
        path: &Path,
        progress: &dyn Fn(usize, u64, &str, bool),
    ) -> Result<&'static str> {
        let ext = path
            .extension()
            .unwrap_or_default()
            .to_string_lossy()
            .to_ascii_lowercase();
        if path.is_file() && (ext == "exe" || (!cfg!(windows) && ext != "so" && crate::engines::verify_executable_format(path).is_ok())) {
            self.register(path)?;
            return Ok("Engine registered. Detection details are in Engine settings.");
        }
        if path.is_file() && ext == "so" {
            self.import_legacy_stock(path)?;
            return Ok("Legacy engine saved");
        }
        if !path.is_file()
            || (!matches!(ext.as_str(), "apk" | "apks" | "xapk" | "apkm") && !game_archive(path)?)
        {
            if path.is_dir()
                && !path.join("mods").is_dir()
                && !["mod.toml", "properties.toml", "mod.json", "info.json"]
                    .iter()
                    .any(|n| path.join(n).is_file())
            {
                if let Some(root) = [
                    path.to_owned(),
                    path.join("resources"),
                    path.join("assets/resources"),
                ]
                .into_iter()
                .find(|p| p.is_dir() && (p != path || p.join("menu.scene").is_file() || p.join("gamedata.gdata").is_file()))
                {
                    self.register_assets(&root)?;
                    return Ok(import_summary(&self.assets));
                }
            }
            let previous = self.assets.clone();
            self.import_package(path, None)?;
            if path.is_file()
                && ext == "zip"
                && self.assets != previous
                && crate::swordfare::available()
                && self.legacy_engine().is_none()
            {
                return Ok(
                    "Assets imported. For Legacy, import the stock ARM64 libswordigo.so separately.",
                );
            }
            return Ok(if self.assets != previous { import_summary(&self.assets) } else { "Import complete" });
        }
        self.extract_assets(path, progress, true)
    }

    pub(crate) fn import_assets_detailed(
        &mut self,
        path: &Path,
        progress: &dyn Fn(usize, u64, &str, bool),
    ) -> Result<&'static str> {
        if !path.is_file() || !game_archive(path)? {
            return Err("Select a game package, not a mod or engine".into());
        }
        self.extract_assets(path, progress, false)
    }

    fn extract_assets(
        &mut self,
        path: &Path,
        progress: &dyn Fn(usize, u64, &str, bool),
        _allow_partial: bool,
    ) -> Result<&'static str> {
        let shared = self.root.join("assets");
        fs::create_dir_all(&shared)?;
        if shared.canonicalize()? != self.root.canonicalize()?.join("assets") {
            return Err("Unexpected managed assets link".into());
        }
        let lock = fs::OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(false)
            .open(shared.join("import.lock"))?;
        lock.try_lock()
            .map_err(|_| "Another asset import is in progress")?;
        // Only quarantine our numeric staging directories, never published assets.
        for entry in fs::read_dir(&shared)? {
            let entry = entry?;
            if let Some(id) = entry
                .file_name()
                .to_str()
                .and_then(|s| s.strip_prefix(".pending-"))
                .and_then(|s| s.parse::<u128>().ok())
                && entry.file_type()?.is_dir()
            {
                fs::rename(
                    entry.path(),
                    shared.join(format!(".interrupted-{id}-{}", stamp())),
                )?;
            }
        }
        let id = stamp();
        let dir = shared.join(format!(".pending-{id}"));
        fs::create_dir(&dir)?;
        let mut pending = Pending(dir, false);
        let mut extraction = Extraction {
            stage: &pending.0,
            files: HashSet::new(),
            hashes: Default::default(),
            remaining: 1 << 30,
            entries: 50000,
            containers: 0,
            identity: None,
            version: None,
            code: None,
            stock: false,
            inventory: Vec::new(),
            progress,
            output_bytes: 0,
        };
        extraction.read(&mut File::open(path)?, 0, memory_budget(), None)?;
        progress(extraction.files.len(), extraction.output_bytes, "", true);
        let resources = pending.0.join("resources");
        if extraction.hashes.is_empty() {
            // A valid split may contain nothing usable by ReCaver. Do not
            // displace the current installation with an empty generation.
            if extraction.stock && crate::swordfare::available() && self.legacy_engine().is_none()
                && self.import_legacy_stock(&pending.0.join("stock.so")).is_ok() {
                return Ok("Legacy engine imported. No resource or music entries found; existing assets retained.");
            }
            return Ok("No recognized resource or music entries found; existing assets retained.");
        }
        fs::create_dir_all(&resources)?;
        validate(&resources)?;
        let missing_menu = startup(&resources).is_err();
        let missing_data = !resources.join("gamedata.gdata").is_file();
        let inventory = File::create_new(pending.0.join("waygate-archive-v1.json"))?;
        serde_json::to_writer(
            &inventory,
            &serde_json::json!({"package":extraction.identity,"version":extraction.version,"versionCode":extraction.code,"entries":extraction.inventory}),
        )?;
        inventory.sync_all()?;
        drop(inventory);
        let stock = if extraction.stock {
            let tmp = shared.join(format!(".stock-{id}.so"));
            fs::rename(pending.0.join("stock.so"), &tmp)?;
            Some(TemporaryStock(tmp))
        } else {
            None
        };
        let manifest = File::create_new(pending.0.join("waygate-integrity-v1.json"))?;
        serde_json::to_writer(&manifest, &extraction.hashes)?;
        manifest.sync_all()?;
        drop(manifest);
        let installed = shared.join(format!("vanilla-{id}"));
        fs::rename(&pending.0, &installed)?;
        pending.0 = installed;
        self.activate_assets(pending.0.join("resources"))?;
        pending.1 = true;
        // A normal asset import also remembers the original ARM64 engine
        // when it matches the known stock build. Other APKs remain valid
        // asset sources for ReCaver without replacing an existing engine.
        let mut engine_available = self.legacy_engine().is_some();
        if crate::swordfare::available() && !engine_available {
            engine_available = stock.is_some_and(|file| self.import_legacy_stock(&file.0).is_ok());
        }
        if missing_menu && missing_data {
            return Ok("Partial assets imported. Missing menu.scene and gamedata.gdata.");
        }
        if missing_menu {
            return Ok("Partial assets imported. Missing menu.scene.");
        }
        if missing_data {
            return Ok("Partial assets imported. Missing gamedata.gdata.");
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Cursor, Write};

    fn archive(name: &str, content: &[u8]) -> Vec<u8> {
        let mut zip = zip::ZipWriter::new(Cursor::new(Vec::new()));
        zip.start_file(name, zip::write::SimpleFileOptions::default())
            .unwrap();
        zip.write_all(content).unwrap();
        zip.finish().unwrap().into_inner()
    }

    #[test]
    fn disk_and_memory_discovery_agree() -> Result<()> {
        let input = archive(
            "unknown.part",
            &archive("wrapper/resources/menu.scene", b"scene"),
        );
        for budget in [0, 65536] {
            let dir = Pending(
                std::env::temp_dir().join(format!("wg-test-{}", stamp())),
                false,
            );
            fs::create_dir(&dir.0)?;
            let mut scan = Extraction {
                stage: &dir.0,
                files: Default::default(),
                hashes: Default::default(),
                remaining: 65536,
                entries: 8,
                containers: 0,
                identity: None,
                version: None,
                code: None,
                stock: false,
                inventory: vec![],
                output_bytes: 0,
                progress: &|_, _, _, _| {},
            };
            scan.read(&mut Cursor::new(&input), 0, budget, None)?;
            assert_eq!(scan.containers, 2);
            assert_eq!(scan.output_bytes, 5);
            assert_eq!(fs::read_dir(&dir.0)?.count(), 1);
            assert_eq!(fs::read(dir.0.join("resources/menu.scene"))?, b"scene");
        }
        Ok(())
    }

    #[test]
    fn integrity_and_manual_registration() -> Result<()> {
        let dir = Pending(
            std::env::temp_dir().join(format!("wg-test-{}", stamp())),
            false,
        );
        fs::create_dir(&dir.0)?;
        let mut lib = Library {
            root: dir.0.clone(),
            profiles: vec![Default::default()],
            ..Default::default()
        };
        let src = dir.0.join("one.apk");
        fs::write(&src, archive("resources/menu.scene", b"menu"))?;
        lib.import(&src)?;
        lib.verify_assets()?;
        let active = lib.assets.clone();
        let partial = dir.0.join("partial.apk");
        fs::write(&partial, archive("resources/partial.pvr", b"partial"))?;
        assert!(lib.import_progress(&partial, &|_| {})?.contains("Missing menu.scene and gamedata.gdata"));
        assert_eq!(fs::read(lib.assets.join("partial.pvr"))?, b"partial");
        assert_eq!(fs::read(active.join("menu.scene"))?, b"menu");
        assert!(lib.verify_assets()?.contains("Missing menu.scene and gamedata.gdata"));
        lib.register_assets(&active)?;
        fs::write(active.join("menu.scene"), b"xxxx")?;
        assert!(lib.verify_assets().is_err());
        lib.import(&src)?;
        lib.verify_assets()?;
        assert_ne!(lib.assets, active);
        assert!(lib.remove_stale_assets().is_err());
        let manual = dir.0.join("é தமிழ்");
        fs::create_dir(&manual)?;
        lib.register_assets(&manual)?;
        assert!(lib.verify_assets()?.contains("Missing menu.scene and gamedata.gdata"));
        fs::write(manual.join("menu.scene"), b"manual")?;
        lib.register_assets(&manual)?;
        fs::rename(&manual, dir.0.join("moved"))?;
        lib.remove_stale_assets()?;
        assert!(lib.assets.as_os_str().is_empty());
        Ok(())
    }
}
