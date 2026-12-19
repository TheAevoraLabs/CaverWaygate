//! Validate and privately stage selected Kiwi bundle data. Never loads a library.
use std::collections::BTreeMap;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Seek, Write};
use std::path::{Path, PathBuf};
use tempfile::TempDir;
use zip::ZipArchive;

type Error = Box<dyn std::error::Error + Send + Sync>;
type Result<T> = std::result::Result<T, Error>;
const MAX_ARCHIVE: u64 = 256 << 20;
const MAX_FILE: u64 = 64 << 20;
const MAX_TOTAL: u64 = 256 << 20;
const MAX_PROPERTIES: u64 = 64 << 10;
const MAX_ENTRIES: usize = 4096;
const ARCH: &str = "libraries/arm64-v8a";

fn invalid(message: &'static str) -> Error {
    io::Error::new(io::ErrorKind::InvalidData, message).into()
}

/// The staging directory is kept alive by this value. Its files are guest
/// data, not trusted host plugins. Pass only to a separate guest loader.
pub struct StagedPackage {
    directory: TempDir,
    pub id: String,
    /// Paths relative to the staging directory, in deterministic lexical order.
    pub guest_libraries: Vec<PathBuf>,
}

impl StagedPackage {
    pub fn path(&self) -> &Path {
        self.directory.path()
    }
}

fn valid_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() <= 512
        && name
            .split('/')
            .all(|p| {
                !p.is_empty() && p.len() <= 240 && p != "." && p != ".."
                    && !p.ends_with(['.', ' '])
                    && !p.chars().any(|c| c.is_control() || matches!(c, '\\' | ':' | '"' | '*' | '?' | '<' | '>' | '|'))
                    && !matches!(
                        p.split('.').next().unwrap().to_ascii_uppercase().as_str(),
                        "CON" | "PRN" | "AUX" | "NUL" | "COM1" | "COM2" | "COM3" | "COM4"
                           | "COM5" | "COM6" | "COM7" | "COM8" | "COM9" | "LPT1" | "LPT2"
                           | "LPT3" | "LPT4" | "LPT5" | "LPT6" | "LPT7" | "LPT8" | "LPT9"
                    )
            })
}

fn take_bounded(input: impl Read, size: u64) -> Result<Vec<u8>> {
    let mut data = Vec::new();
    input.take(size + 1).read_to_end(&mut data)?;
    if data.len() as u64 != size {
        return Err(invalid("ZIP expanded size does not match metadata"));
    }
    Ok(data)
}

/// Check ELF class, encoding, version, machine, object type and table bounds.
/// This is a format check only, not a claim of safe code or Android linkage.
fn arm64_elf(data: &[u8]) -> bool {
    if data.len() < 64 || &data[..7] != b"\x7fELF\x02\x01\x01" {
        return false;
    }
    let u16_at = |i| u16::from_le_bytes(data[i..i + 2].try_into().unwrap());
    let u32_at = |i| u32::from_le_bytes(data[i..i + 4].try_into().unwrap());
    let u64_at = |i| u64::from_le_bytes(data[i..i + 8].try_into().unwrap());
    if u16_at(16) != 3 || u16_at(18) != 183 || u32_at(20) != 1 || u16_at(52) != 64
        || u16_at(54) != 56
    {
        return false;
    }
    let offset = u64_at(32);
    let count = u16_at(56) as u64;
    if offset < 64 || count == 0 || offset.checked_add(count * 56)
        .is_none_or(|end| end > data.len() as u64)
    {
        return false;
    }
    let mut load = false;
    for i in (offset as usize..offset as usize + count as usize * 56).step_by(56) {
        if u32_at(i) != 1 {
            continue;
        }
        let filesz = u64_at(i + 32);
        let memsz = u64_at(i + 40);
        if filesz > memsz || u64_at(i + 8).checked_add(filesz)
            .is_none_or(|end| end > data.len() as u64)
        {
            return false;
        }
        load |= filesz > 0;
    }
    load
}

struct Entry {
    path: String,
    index: usize,
    directory: bool,
    size: u64,
}

fn install_file(root: &Path, relative: &str, bytes: &[u8]) -> Result<()> {
    let path = root.join(relative);
    fs::create_dir_all(path.parent().ok_or_else(|| invalid("missing parent"))?)?;
    OpenOptions::new().write(true).create_new(true).open(path)?.write_all(bytes)?;
    Ok(())
}

/// Create a fresh private directory under the system temporary directory.
/// On any error the partially staged data is deleted before returning.
pub fn stage_kiwi_zip(path: &Path) -> Result<StagedPackage> {
    if !fs::metadata(path)?.is_file() {
        return Err(invalid("input must be a regular file"));
    }
    let file = File::open(path)?;
    let metadata = file.metadata()?;
    if !metadata.is_file() || metadata.len() > MAX_ARCHIVE {
        return Err(invalid("input must be a bounded regular file"));
    }
    stage(file)
}

// zip 4.6 indexes entries by name and otherwise silently collapses exact
// duplicates. Count the physical entries first and require all to survive.
fn check_central<R: Read + Seek>(input: &mut R) -> Result<(u64, usize)> {
    use std::io::SeekFrom;
    let len = input.seek(SeekFrom::End(0))?;
    if !(22..=MAX_ARCHIVE).contains(&len) {
        return Err(invalid("ZIP size outside allowed bounds"));
    }
    let tail_len = len.min(22 + u16::MAX as u64);
    input.seek(SeekFrom::Start(len - tail_len))?;
    let mut tail = vec![0; tail_len as usize];
    input.read_exact(&mut tail)?;
    let end = (0..=tail.len() - 22).rev().find(|&i| {
        tail[i..i + 4] == [0x50, 0x4b, 5, 6]
            && i + 22 + u16::from_le_bytes([tail[i + 20], tail[i + 21]]) as usize == tail.len()
    }).ok_or_else(|| invalid("invalid ZIP end record"))?;
    let read16 = |i| u16::from_le_bytes(tail[end+i..end+i+2].try_into().unwrap());
    let read32 = |i| u32::from_le_bytes(tail[end+i..end+i+4].try_into().unwrap()) as u64;
    let count = read16(10) as usize;
    let start = read32(16);
    let central_size = read32(12);
    if read16(4) != 0 || read16(6) != 0 || read16(8) as usize != count
        || count > MAX_ENTRIES || start + central_size != len - tail_len + end as u64
    {
        return Err(invalid("ZIP64, split, prefixed, or inconsistent ZIP not supported"));
    }
    let mut pos = start;
    input.seek(SeekFrom::Start(pos))?;
    for _ in 0..count {
        let mut fixed = [0; 46];
        if pos + 46 > start + central_size {
            return Err(invalid("truncated central directory"));
        }
        input.read_exact(&mut fixed)?;
        if fixed[..4] != [0x50, 0x4b, 1, 2] {
            return Err(invalid("invalid central-directory record"));
        }
        let field = |i| u16::from_le_bytes([fixed[i], fixed[i + 1]]) as u64;
        let skip = field(28) + field(30) + field(32);
        pos += 46 + skip;
        if pos > start + central_size {
            return Err(invalid("invalid central-directory record length"));
        }
        input.seek(SeekFrom::Current(skip as i64))?;
    }
    if pos != start + central_size {
        return Err(invalid("central directory count mismatch"));
    }
    input.seek(SeekFrom::Start(0))?;
    Ok((start, count))
}

fn stage<R: Read + Seek>(mut input: R) -> Result<StagedPackage> {
    let (start, count) = check_central(&mut input)?;
    let mut zip = ZipArchive::new(input)?;
    if zip.len() != count || zip.central_directory_start() != start || zip.offset() != 0 {
        return Err(invalid("duplicate or inconsistent ZIP entries"));
    }
    if zip.len() > MAX_ENTRIES {
        return Err(invalid("too many ZIP entries"));
    }
    let mut entries = BTreeMap::new();
    for index in 0..zip.len() {
        let file = zip.by_index(index)?;
        let path = std::str::from_utf8(file.name_raw())?;
        let directory = path.ends_with('/');
        let name = path.strip_suffix('/').unwrap_or(path);
        if !valid_name(name) {
            return Err(invalid("unsafe ZIP path"));
        }
        let mode = file.unix_mode().unwrap_or(0) & 0o170000;
        if mode != 0 && mode != if directory { 0o040000 } else { 0o100000 } {
            return Err(invalid("ZIP links and non-regular entries are not allowed"));
        }
        let key = name.to_lowercase();
        let entry = Entry { path: name.to_owned(), index, directory, size: file.size() };
        if entries.insert(key, entry).is_some() {
            return Err(invalid("duplicate ZIP path"));
        }
    }
    let mut directories = BTreeMap::new();
    for (key, entry) in &entries {
        let mut ancestor = key.as_str();
        let mut original = entry.path.as_str();
        while let (Some((parent, _)), Some((real_parent, _))) =
            (ancestor.rsplit_once('/'), original.rsplit_once('/'))
        {
            if entries.get(parent).is_some_and(|e| !e.directory || e.path != real_parent) {
                return Err(invalid("ZIP file/directory or path case collision"));
            }
            if directories.insert(parent, real_parent).is_some_and(|old| old != real_parent) {
                return Err(invalid("ZIP implicit path case collision"));
            }
            ancestor = parent;
            original = real_parent;
        }
    }
    let props = entries.get("properties.toml")
        .filter(|e| e.path == "properties.toml" && !e.directory && e.size <= MAX_PROPERTIES)
        .ok_or_else(|| invalid("expected bounded root properties.toml"))?;
    let raw_props = take_bounded(zip.by_index(props.index)?, props.size)?;
    let doc: toml::Table = toml::from_str(std::str::from_utf8(&raw_props)?)?;
    let id = doc.get("mod").and_then(|v| v.get("id")).and_then(toml::Value::as_str)
        .filter(|s| valid_name(s) && s.len() <= 80 && s.bytes().all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b)))
        .ok_or_else(|| invalid("expected valid [mod] id"))?
        .to_owned();

    let arch_exists = entries.values().any(|e| {
        (e.path == ARCH && e.directory) || e.path.strip_prefix(ARCH).is_some_and(|p| p.starts_with('/'))
    });
    let lib_prefix = if arch_exists { "libraries/arm64-v8a/" } else { "libraries/" };
    let mut total = props.size;
    let mut selected = Vec::new();
    for e in entries.values().filter(|e| !e.directory) {
        let library = e.path.strip_prefix(lib_prefix)
            .is_some_and(|p| !p.contains('/') && !p.starts_with('.') && p.ends_with(".so"));
        if !library && !e.path.starts_with("resources/") {
            continue;
        }
        total = total.checked_add(e.size).ok_or_else(|| invalid("ZIP size overflow"))?;
        if total > MAX_TOTAL || e.size > MAX_FILE {
            return Err(invalid("staging size limit exceeded"));
        }
        selected.push((e, library));
    }

    let directory = tempfile::Builder::new().prefix("sre-kiwi-").tempdir()?;
    install_file(directory.path(), "properties.toml", &raw_props)?;
    let mut guest_libraries = Vec::new();
    for (e, library) in selected {
        let data = take_bounded(zip.by_index(e.index)?, e.size)?;
        if library && !arm64_elf(&data) {
            return Err(invalid("selected guest library is not an AArch64 ELF shared object"));
        }
        install_file(directory.path(), &e.path, &data)?;
        if library {
            guest_libraries.push(PathBuf::from(&e.path));
        }
    }
    Ok(StagedPackage { directory, id, guest_libraries })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;
    use zip::{write::SimpleFileOptions, ZipWriter};

    const PROPS: &[u8] = b"[mod]\nid = 'phase-f'\n";

    fn zip(files: &[(&str, &[u8])]) -> Vec<u8> {
        let mut zip = ZipWriter::new(Cursor::new(vec![]));
        for (path, data) in files {
            if path.ends_with('/') {
                zip.add_directory(*path, SimpleFileOptions::default()).unwrap();
            } else {
                zip.start_file(*path, SimpleFileOptions::default()).unwrap();
                zip.write_all(data).unwrap();
            }
        }
        zip.finish().unwrap().into_inner()
    }

    fn elf(machine: u8) -> Vec<u8> {
        let mut data = vec![0; 120];
        data[..7].copy_from_slice(b"\x7fELF\x02\x01\x01");
        data[16] = 3;
        data[18] = machine;
        data[20] = 1;
        data[32] = 64;
        data[52] = 64;
        data[54] = 56;
        data[56] = 1;
        data[64] = 1;
        data[96] = 120;
        data[104] = 120;
        data
    }

    #[test]
    fn precedence_and_data_only_staging() {
        let data = zip(&[
            ("properties.toml", PROPS),
            ("libraries/arm64-v8a/guest.so", &elf(183)),
            ("libraries/guest.so", &elf(40)),
            ("resources/a.scene", b"scene"),
            ("saves/file.gplayer", b"not imported"),
            ("data/config", b"not imported"),
        ]);
        let package = stage(Cursor::new(data)).unwrap();
        assert_eq!(package.id, "phase-f");
        assert_eq!(package.guest_libraries, [PathBuf::from("libraries/arm64-v8a/guest.so")]);
        let stage_dir = package.path().to_owned();
        assert_eq!(fs::read(stage_dir.join("resources/a.scene")).unwrap(), b"scene");
        for ignored in ["saves", "data", "libraries/guest.so"] {
            assert!(!stage_dir.join(ignored).exists());
        }
        drop(package);
        assert!(!stage_dir.exists());
    }

    #[test]
    fn flat_only_when_arch_directory_absent() {
        let props = ("properties.toml", PROPS);
        let lib = elf(183);
        let flat = ("libraries/guest.so", lib.as_slice());
        assert_eq!(stage(Cursor::new(zip(&[props, flat]))).unwrap().guest_libraries.len(), 1);
        assert!(stage(Cursor::new(zip(&[props, flat, ("libraries/arm64-v8a/", b"")])))
            .unwrap().guest_libraries.is_empty());
    }

    #[test]
    fn rejects_invalid_metadata_and_wrong_abi() {
        for files in [
            vec![("wrapped/properties.toml", PROPS)],
            vec![("properties.toml", b"[mod]\nid = '..'" as &[u8])],
            vec![("properties.toml", PROPS), ("libraries/wrong.so", &elf(40))],
            vec![("properties.toml", PROPS), ("libraries/broken.so", b"not an ELF")],
        ] {
            assert!(stage(Cursor::new(zip(&files))).is_err());
        }
    }

    #[test]
    fn rejects_bad_paths_and_physical_duplicates() {
        for bad in ["../bad", "/bad", "resources/../bad", "resources\\bad"] {
            assert!(stage(Cursor::new(zip(&[("properties.toml", PROPS), (bad, b"x")]))).is_err());
        }
        let mut bytes = zip(&[("properties.toml", PROPS), ("resources/a", b"x"), ("resources/b", b"y")]);
        for index in 0..=bytes.len() - 11 {
            if &bytes[index..index+11] == b"resources/b" {
                bytes[index+10] = b'a';
            }
        }
        assert!(stage(Cursor::new(bytes)).is_err());
        assert!(stage(Cursor::new(zip(&[("properties.toml", PROPS), ("resources/A", b"x"), ("resources/a", b"y")]))).is_err());
    }
}
