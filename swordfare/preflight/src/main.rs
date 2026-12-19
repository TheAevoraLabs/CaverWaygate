// SPDX-License-Identifier: GPL-3.0-only
mod elf;

use sha2::{Digest, Sha256};
use std::{
    fs::File,
    io::{Cursor, Read, Seek, Write},
    path::Path,
    process::ExitCode,
};

type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;
const GUEST: &str = "lib/arm64-v8a/libswordigo.so";
const OPENAL: &str = "lib/arm64-v8a/libopenal-soft.so";
const ENGINE_SHA256: &str = "c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d";
const LIB_LIMIT: u64 = 64 << 20;
const SPLIT_LIMIT: u64 = 128 << 20;
const BUNDLE_LIMIT: u64 = 512 << 20;
const ENTRY_LIMIT: usize = 50_000;
const SPLIT_COUNT_LIMIT: usize = 64;

#[derive(Default)]
struct Inventory {
    engine: Option<Vec<u8>>,
    openal: bool,
}

fn read_bounded(file: &mut zip::read::ZipFile<'_, impl Read>, limit: u64) -> Result<Vec<u8>> {
    let size = file.size();
    if file.is_symlink() || file.is_dir() || size > limit {
        return Err("Invalid or oversized package member".into());
    }
    let mut bytes = Vec::new();
    file.take(size + 1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 != size {
        return Err("Archive member size does not match its header".into());
    }
    Ok(bytes)
}

impl Inventory {
    fn inspect_apk(&mut self, input: impl Read + Seek, entries_left: &mut usize) -> Result<()> {
        let mut zip = zip::ZipArchive::new(input)?;
        *entries_left = entries_left.checked_sub(zip.len()).ok_or("Too many ZIP entries")?;
        for i in 0..zip.len() {
            let mut file = zip.by_index(i)?;
            match file.name() {
                GUEST => {
                    if self.engine.is_some() {
                        return Err("Multiple ARM64 Swordigo libraries in the package".into());
                    }
                    self.engine = Some(read_bounded(&mut file, LIB_LIMIT)?);
                }
                OPENAL if !file.is_dir() && !file.is_symlink() => self.openal = true,
                _ => {}
            }
        }
        Ok(())
    }
}

fn inspect(path: &Path) -> Result<Inventory> {
    let ext = path.extension().and_then(|x| x.to_str()).unwrap_or("").to_ascii_lowercase();
    let mut inventory = Inventory::default();
    let mut entries_left = ENTRY_LIMIT;
    let input = File::open(path)?;
    match ext.as_str() {
        "apk" => inventory.inspect_apk(input, &mut entries_left)?,
        "so" => {
            let mut bytes = Vec::new();
            input.take(LIB_LIMIT + 1).read_to_end(&mut bytes)?;
            if bytes.len() as u64 > LIB_LIMIT { return Err("Stock ELF exceeds 64 MiB".into()); }
            inventory.engine = Some(bytes);
        }
        "apks" | "apkm" | "xapk" => {
            let mut zip = zip::ZipArchive::new(input)?;
            entries_left = entries_left.checked_sub(zip.len()).ok_or("Too many ZIP entries")?;
            let mut bytes_left = BUNDLE_LIMIT;
            let mut splits_left = SPLIT_COUNT_LIMIT;
            for i in 0..zip.len() {
                let mut file = zip.by_index(i)?;
                if !file.name().to_ascii_lowercase().ends_with(".apk") || file.is_dir() {
                    continue;
                }
                splits_left = splits_left.checked_sub(1).ok_or("Too many APK splits")?;
                bytes_left = bytes_left.checked_sub(file.size()).ok_or("APK bundle exceeds read budget")?;
                let bytes = read_bounded(&mut file, SPLIT_LIMIT)?;
                inventory.inspect_apk(Cursor::new(bytes), &mut entries_left)?;
            }
        }
        _ => return Err("Expected the stock ARM64 .so or an APK, APKS, APKM or XAPK package".into()),
    }
    Ok(inventory)
}

fn validate_elf(image: &[u8]) -> Result<()> {
    if image.len() < 64 || !image.starts_with(b"\x7fELF\x02\x01\x01")
        || image[16..20] != [3, 0, 183, 0] || image[20..24] != [1, 0, 0, 0]
    {
        return Err("Expected a little-endian Android AArch64 shared object".into());
    }
    Ok(())
}

fn run() -> Result<()> {
    let mut args = std::env::args_os().skip(1);
    const USAGE: &str = "Usage: swordfare-preflight [--vector2-probe-bytes | --list-imports | --write-runner-plan | --extract-stock-engine] <libswordigo.so|game.apk|apks|apkm|xapk>";
    let first = args.next().ok_or(USAGE)?;
    if first == "--write-plugin-plan" {
        let plugin = args.next().ok_or("Expected selected ARM64 plugin .so")?;
        let slot=match args.next(){Some(value)=>value.to_str().ok_or("Invalid plugin slot")?.parse::<u64>()?,None=>0};
        if slot>7 || args.next().is_some() { return Err("Expected plugin SLOT in 0..7".into()); }
        let name=Path::new(&plugin).file_name().and_then(|p|p.to_str()).ok_or("Invalid plugin filename")?;
        let mut file = File::open(&plugin)?;
        let mut data = Vec::new();
        Read::by_ref(&mut file).take(LIB_LIMIT + 1).read_to_end(&mut data)?;
        if data.len() as u64 > LIB_LIMIT { return Err("Plugin ELF exceeds 64 MiB".into()); }
        let mut image = elf::load(&data,0x3000_0000+slot*(64<<20))?;
        image.collect_plugin_exports(&data)?;
        let mut output = std::io::BufWriter::new(std::io::stdout().lock());
        image.write_plugin_plan(&mut output,name)?;
        output.flush()?;
        return Ok(());
    }
    let mode = match first.to_str() {
        Some("--vector2-probe-bytes") => 1,
        Some("--list-imports") => 2,
        Some("--write-runner-plan") => 3,
        Some("--extract-stock-engine") => 4,
        Some(arg) if arg.starts_with("--") => return Err(USAGE.into()),
        _ => 0,
    };
    let package = if mode == 0 { first } else { args.next().ok_or(USAGE)? };
    if args.next().is_some() {
        return Err(USAGE.into());
    }
    let inventory = inspect(Path::new(&package))?;
    let image = inventory.engine.ok_or("No ARM64 libswordigo.so found in package")?;
    validate_elf(&image)?;
    let sha = format!("{:x}", Sha256::digest(&image));
    if sha != ENGINE_SHA256 {
        return Err(format!("Unsupported ARM64 engine image (SHA-256 {sha}); expected stock Swordigo 1.4.13 build 49").into());
    }
    if mode == 4 { std::io::stdout().lock().write_all(&image)?; return Ok(()); }
    let loaded = elf::load(&image, 0x0100_0000)?;
    if mode == 1 {
        std::io::stdout().lock().write_all(loaded.vector2_probe()?)?;
        return Ok(());
    }
    if mode == 3 {
        let mut output = std::io::BufWriter::new(std::io::stdout().lock());
        loaded.write_plan(&mut output)?;
        output.flush()?;
        return Ok(());
    }
    if mode == 2 {
        for name in loaded.imports {
            println!("{name}");
        }
        return Ok(());
    }
    println!("engine=Swordigo-1.4.13-49 abi=android-arm64 engine_bytes={} sha256={sha} openal_entry={} executed=false",
             image.len(), inventory.openal);
    println!("load_segments={} mapped_bytes={} relative_relocations={} local_symbol_relocations={} pending_relocations={} unique_imports={} initializers={} needed={}",
             loaded.load_segments, loaded.bytes.len(), loaded.relatives, loaded.local_symbols, loaded.imports_pending, loaded.imports.len(), loaded.initializers.len(), loaded.needed.join(","));
    Ok(())
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(err) => {
            eprintln!("swordfare-preflight: {err}");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use zip::{ZipWriter, write::SimpleFileOptions};

    fn apk(entries: &[(&str, &[u8])]) -> Cursor<Vec<u8>> {
        let mut zip = ZipWriter::new(Cursor::new(Vec::new()));
        for (name, bytes) in entries {
            zip.start_file(*name, SimpleFileOptions::default()).unwrap();
            zip.write_all(bytes).unwrap();
        }
        let mut bytes = zip.finish().unwrap();
        bytes.set_position(0);
        bytes
    }

    #[test]
    fn identifies_exact_guest_and_audio_entry() {
        let mut inventory = Inventory::default();
        inventory.inspect_apk(apk(&[(GUEST, b"guest"), (OPENAL, b"al"),
            ("lib/armeabi-v7a/libswordigo.so", b"32")]), &mut { ENTRY_LIMIT }).unwrap();
        assert_eq!(inventory.engine.as_deref(), Some(b"guest".as_slice()));
        assert!(inventory.openal);
    }

    #[test]
    fn rejects_second_guest_across_splits() {
        let mut inventory = Inventory::default();
        let mut budget = 2;
        inventory.inspect_apk(apk(&[(GUEST, b"a")]), &mut budget).unwrap();
        assert!(inventory.inspect_apk(apk(&[(GUEST, b"b")]), &mut budget)
            .unwrap_err().to_string().contains("Multiple ARM64"));
    }

    #[test]
    fn rejects_archives_over_entry_budget() {
        assert!(Inventory::default().inspect_apk(apk(&[(GUEST, b"a")]), &mut 0).is_err());
    }

    #[test]
    fn checks_elf_type_and_architecture() {
        let mut image = [0u8; 64];
        image[..7].copy_from_slice(b"\x7fELF\x02\x01\x01");
        image[16..24].copy_from_slice(&[3, 0, 183, 0, 1, 0, 0, 0]);
        assert!(validate_elf(&image).is_ok());
        assert!(validate_elf(&image[..20]).is_err());
        image[18] = 40;
        assert!(validate_elf(&image).is_err());
    }
}
