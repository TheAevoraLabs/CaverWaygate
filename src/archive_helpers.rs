// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

//! Reusable archive classification, safe path validation, and metadata helpers.
//!
//! These helpers are pure inspection utilities designed to be shared by Waygate's
//! importer backend and UI reporting layers without owning extraction policy or
//! registration state.

use std::collections::{BTreeSet, HashMap};
use std::io::{Read, Seek};
use std::path::Path;

/// Maximum permitted archive entry path length in bytes.
pub const MAX_ARCHIVE_PATH_LEN: usize = 512;

/// Maximum number of entries inspected during summary classification.
pub const MAX_SUMMARY_ENTRIES: usize = 50_000;

/// Detected binary container signature from leading magic bytes.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ArchiveSignature {
    /// Standard PKZIP container (`PK\x03\x04`, `PK\x05\x06`, or `PK\x07\x08`).
    Zip,
    /// Android package (ZIP with APK/bundle extension hint or Android markers).
    Apk,
    /// Split APK bundle container (`.apks`, `.apkm`, or `.xapk`).
    SplitBundle,
    /// Gzip-compressed stream (`1F 8B`).
    Gzip,
    /// POSIX ustar tar archive.
    Tar,
    /// 7-Zip archive (`37 7A BC AF 27 1C`).
    SevenZ,
    /// RAR archive (`52 61 72 21 1A 07`).
    Rar,
    /// ELF shared library or executable (`7F 45 4C 46`).
    Elf,
    /// Portable Executable / Windows DLL or EXE (`4D 5A`).
    Pe,
    /// Unrecognized or truncated magic sequence.
    Unknown,
}

impl ArchiveSignature {
    pub fn label(self) -> &'static str {
        match self {
            Self::Zip => "ZIP archive",
            Self::Apk => "Android APK",
            Self::SplitBundle => "Split APK bundle",
            Self::Gzip => "Gzip stream",
            Self::Tar => "TAR archive",
            Self::SevenZ => "7-Zip archive",
            Self::Rar => "RAR archive",
            Self::Elf => "ELF binary / shared library",
            Self::Pe => "Windows PE executable / DLL",
            Self::Unknown => "Unknown format",
        }
    }

    pub fn is_zip_family(self) -> bool {
        matches!(self, Self::Zip | Self::Apk | Self::SplitBundle)
    }

    pub fn is_supported_import_container(self) -> bool {
        matches!(self, Self::Zip | Self::Apk | Self::SplitBundle | Self::Elf)
    }
}

/// Sniff container format from leading bytes and an optional filename/extension hint.
pub fn classify_signature(header: &[u8], file_name_hint: Option<&str>) -> ArchiveSignature {
    let ext = file_name_hint
        .and_then(|name| Path::new(name).extension())
        .map(|e| e.to_string_lossy().to_ascii_lowercase());

    if header.len() >= 4 {
        let is_zip = matches!(
            &header[..4],
            [0x50, 0x4B, 0x03, 0x04] | [0x50, 0x4B, 0x05, 0x06] | [0x50, 0x4B, 0x07, 0x08]
        );
        if is_zip {
            return match ext.as_deref() {
                Some("apk") => ArchiveSignature::Apk,
                Some("apks" | "apkm" | "xapk") => ArchiveSignature::SplitBundle,
                _ => ArchiveSignature::Zip,
            };
        }
        if header[..4] == [0x7F, b'E', b'L', b'F'] {
            return ArchiveSignature::Elf;
        }
    }

    if header.len() >= 6 && header[..6] == [0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C] {
        return ArchiveSignature::SevenZ;
    }

    if header.len() >= 6 && header[..6] == [0x52, 0x61, 0x72, 0x21, 0x1A, 0x07] {
        return ArchiveSignature::Rar;
    }

    if header.len() >= 2 {
        if header[..2] == [0x1F, 0x8B] {
            return ArchiveSignature::Gzip;
        }
        if header[..2] == [b'M', b'Z'] {
            return ArchiveSignature::Pe;
        }
    }

    if header.len() >= 262 && &header[257..262] == b"ustar" {
        return ArchiveSignature::Tar;
    }

    ArchiveSignature::Unknown
}

/// Reason a candidate archive entry path was rejected as unsafe.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum UnsafePathReason {
    TooLong { len: usize, max: usize },
    ForbiddenChar(char),
    EmptySegment,
    RelativeTraversal(String),
    TrailingDotOrSpace(String),
    ControlChar,
    WindowsReservedDevice(String),
}

impl std::fmt::Display for UnsafePathReason {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::TooLong { len, max } => {
                write!(f, "path length {len} exceeds maximum {max} bytes")
            }
            Self::ForbiddenChar(ch) => write!(f, "forbidden character {:?}", ch),
            Self::EmptySegment => write!(f, "empty or leading/duplicate path segment"),
            Self::RelativeTraversal(seg) => write!(f, "relative traversal segment {:?}", seg),
            Self::TrailingDotOrSpace(seg) => {
                write!(f, "segment {:?} ends with a dot or space", seg)
            }
            Self::ControlChar => write!(f, "contains control character"),
            Self::WindowsReservedDevice(stem) => {
                write!(f, "Windows reserved device name {:?}", stem)
            }
        }
    }
}

/// Error returned by [`validate_safe_path`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SafePathError {
    pub path: String,
    pub reason: UnsafePathReason,
}

impl std::fmt::Display for SafePathError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "Unsafe archive path ({}): {}", self.reason, self.path)
    }
}

impl std::error::Error for SafePathError {}

/// Validate an archive entry path for cross-platform safety (POSIX and Windows).
pub fn validate_safe_path(name: &str) -> Result<(), SafePathError> {
    let err = |reason| SafePathError {
        path: name.to_owned(),
        reason,
    };

    if name.len() > MAX_ARCHIVE_PATH_LEN {
        return Err(err(UnsafePathReason::TooLong {
            len: name.len(),
            max: MAX_ARCHIVE_PATH_LEN,
        }));
    }

    if name.is_empty() {
        return Err(err(UnsafePathReason::EmptySegment));
    }

    for ch in ['\\', ':', '\0', '*', '?', '"', '<', '>', '|'] {
        if name.contains(ch) {
            return Err(err(UnsafePathReason::ForbiddenChar(ch)));
        }
    }

    if name.chars().any(char::is_control) {
        return Err(err(UnsafePathReason::ControlChar));
    }

    for part in name.trim_end_matches('/').split('/') {
        if part.is_empty() {
            return Err(err(UnsafePathReason::EmptySegment));
        }
        if matches!(part, "." | "..") {
            return Err(err(UnsafePathReason::RelativeTraversal(part.to_owned())));
        }
        if part.ends_with(['.', ' ']) {
            return Err(err(UnsafePathReason::TrailingDotOrSpace(part.to_owned())));
        }
        let stem = part
            .split('.')
            .next()
            .unwrap_or("")
            .trim()
            .to_ascii_uppercase();
        if matches!(
            stem.as_str(),
            "CON" | "PRN" | "AUX" | "NUL" | "CONIN$" | "CONOUT$"
        ) || ((stem.starts_with("COM") || stem.starts_with("LPT"))
            && stem.chars().count() == 4
            && stem.ends_with([
                '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '¹', '²', '³',
            ]))
        {
            return Err(err(UnsafePathReason::WindowsReservedDevice(stem)));
        }
    }

    Ok(())
}

/// CPU architecture / Android ABI identifier.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum NativeAbi {
    Arm64V8a,
    ArmeabiV7a,
    X86_64,
    X86,
    Unknown,
}

impl NativeAbi {
    pub fn token(self) -> &'static str {
        match self {
            Self::Arm64V8a => "arm64-v8a",
            Self::ArmeabiV7a => "armeabi-v7a",
            Self::X86_64 => "x86_64",
            Self::X86 => "x86",
            Self::Unknown => "unknown",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Arm64V8a => "ARM64 (arm64-v8a)",
            Self::ArmeabiV7a => "ARM32 (armeabi-v7a)",
            Self::X86_64 => "x86-64",
            Self::X86 => "x86 (32-bit)",
            Self::Unknown => "Unknown ABI",
        }
    }

    pub fn is_android_arm64(self) -> bool {
        self == Self::Arm64V8a
    }
}

/// Identify native library ABI from an archive entry path (e.g. `lib/arm64-v8a/libswordigo.so`).
pub fn abi_from_path(entry_name: &str) -> Option<NativeAbi> {
    let lower = entry_name.to_ascii_lowercase();
    if !lower.ends_with(".so") && !lower.ends_with(".dll") && !lower.ends_with(".dylib") {
        return None;
    }
    if lower.contains("/arm64-v8a/") || lower.starts_with("arm64-v8a/") {
        Some(NativeAbi::Arm64V8a)
    } else if lower.contains("/armeabi-v7a/") || lower.starts_with("armeabi-v7a/") {
        Some(NativeAbi::ArmeabiV7a)
    } else if lower.contains("/x86_64/") || lower.starts_with("x86_64/") {
        Some(NativeAbi::X86_64)
    } else if lower.contains("/x86/") || lower.starts_with("x86/") {
        Some(NativeAbi::X86)
    } else {
        Some(NativeAbi::Unknown)
    }
}

/// Identify native architecture from ELF header bytes (`EI_CLASS`, `EI_DATA`, `e_machine`).
pub fn abi_from_elf_header(bytes: &[u8]) -> Option<NativeAbi> {
    if bytes.len() < 20 || &bytes[..4] != b"\x7FELF" {
        return None;
    }
    let class = bytes[4];
    let data = bytes[5];
    let machine = match data {
        1 => u16::from_le_bytes([bytes[18], bytes[19]]),
        2 => u16::from_be_bytes([bytes[18], bytes[19]]),
        _ => return Some(NativeAbi::Unknown),
    };
    Some(match (class, machine) {
        (2, 183) => NativeAbi::Arm64V8a,  // EM_AARCH64
        (1, 40) => NativeAbi::ArmeabiV7a, // EM_ARM
        (2, 62) => NativeAbi::X86_64,     // EM_X86_64
        (1, 3) => NativeAbi::X86,         // EM_386
        _ => NativeAbi::Unknown,
    })
}

/// High-level semantic role of an entry inside an archive.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum EntryKind {
    Directory,
    /// Game resource file mapped to a normalized relative destination (`resources/...`).
    Resource { normalized: String },
    /// Soundtrack file mapped to a normalized relative destination (`music/<track>.<ext>`).
    Soundtrack { normalized: String },
    /// Native shared library (with optional ABI inferred from path).
    NativeLibrary { abi: NativeAbi, name: String },
    /// Nested container such as a split `.apk` inside `.apks`/`.apkm`/`.xapk`.
    NestedArchive { name: String },
    /// Manifest or bundle descriptor (`AndroidManifest.xml`, `manifest.json`, `info.json`, `mod.json`).
    Manifest { name: String },
    /// Other non-extracted archive entry (e.g. dex, metadata, signatures).
    Ignored,
    /// Entry rejected by safe path validation.
    Unsafe(UnsafePathReason),
}

/// Classify an archive entry name and identify resource/soundtrack candidates.
pub fn classify_entry(name: &str, is_dir: bool, allow_nested_apk: bool) -> EntryKind {
    if let Err(err) = validate_safe_path(name) {
        return EntryKind::Unsafe(err.reason);
    }
    if is_dir || name.ends_with('/') {
        return EntryKind::Directory;
    }

    let lower = name.to_ascii_lowercase();

    if allow_nested_apk && lower.ends_with(".apk") {
        return EntryKind::NestedArchive {
            name: name.to_owned(),
        };
    }

    if let Some(rel) = normalize_resource_candidate(name) {
        return EntryKind::Resource { normalized: rel };
    }

    if let Some(rel) = normalize_soundtrack_candidate(name) {
        return EntryKind::Soundtrack { normalized: rel };
    }

    if let Some(abi) = abi_from_path(name) {
        let base = name.rsplit('/').next().unwrap_or(name).to_owned();
        return EntryKind::NativeLibrary { abi, name: base };
    }

    if matches!(
        lower.as_str(),
        "androidmanifest.xml" | "manifest.json" | "info.json" | "mod.json" | "toc.pb"
    ) {
        return EntryKind::Manifest {
            name: name.to_owned(),
        };
    }

    EntryKind::Ignored
}

/// Normalize a resource entry path to `resources/<rel>` when it matches known layouts.
pub fn normalize_resource_candidate(name: &str) -> Option<String> {
    let rest = name
        .strip_prefix("assets/resources/")
        .or_else(|| name.strip_prefix("resources/"))?;
    if rest.is_empty() || rest.ends_with('/') {
        return None;
    }
    let normalized = format!("resources/{rest}");
    validate_safe_path(&normalized).ok()?;
    Some(normalized)
}

/// Normalize a soundtrack entry path to `music/<track>.<ext>` when it matches known layouts.
pub fn normalize_soundtrack_candidate(name: &str) -> Option<String> {
    let rest = name
        .strip_prefix("res/raw/music_")
        .or_else(|| name.strip_prefix("assets/music/"))
        .or_else(|| name.strip_prefix("music/"))?;
    let (track, ext) = rest.rsplit_once('.')?;
    let ext = ext.to_ascii_lowercase();
    if track.is_empty() || track.contains('/') || !matches!(ext.as_str(), "mp3" | "ogg") {
        return None;
    }
    let normalized = format!("music/{}.{ext}", track.replace('-', "_"));
    validate_safe_path(&normalized).ok()?;
    Some(normalized)
}

/// Case-insensitive collision record for normalized archive outputs.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EntryConflict {
    pub normalized_key: String,
    pub first_source: String,
    pub duplicate_source: String,
}

/// Tracks normalized destinations (case-insensitive) to catch cross-platform collisions.
#[derive(Default, Debug)]
pub struct ConflictTracker {
    seen: HashMap<String, String>,
    pub conflicts: Vec<EntryConflict>,
}

impl ConflictTracker {
    pub fn record(&mut self, source_entry: &str, normalized_dest: &str) -> bool {
        let key = normalized_dest.to_lowercase();
        if let Some(first) = self.seen.get(&key) {
            self.conflicts.push(EntryConflict {
                normalized_key: key,
                first_source: first.clone(),
                duplicate_source: source_entry.to_owned(),
            });
            false
        } else {
            self.seen.insert(key, source_entry.to_owned());
            true
        }
    }
}

/// Summary metadata produced by inspecting a ZIP-family archive without extracting it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ArchiveSummary {
    pub signature: ArchiveSignature,
    pub total_entries: usize,
    pub total_uncompressed_bytes: u64,
    pub resource_count: usize,
    pub soundtrack_count: usize,
    pub nested_archives: Vec<String>,
    pub native_abis: BTreeSet<NativeAbi>,
    pub manifests: Vec<String>,
    pub unsafe_entries: Vec<(String, UnsafePathReason)>,
    pub conflicts: Vec<EntryConflict>,
    pub unicode_entry_count: usize,
    pub has_menu_scene: bool,
    pub truncated: bool,
}

impl ArchiveSummary {
    pub fn has_game_assets(&self) -> bool {
        self.resource_count > 0 || self.soundtrack_count > 0
    }

    pub fn has_stock_arm64_hint(&self) -> bool {
        self.native_abis.contains(&NativeAbi::Arm64V8a)
    }

    pub fn is_clean(&self) -> bool {
        self.unsafe_entries.is_empty() && self.conflicts.is_empty() && !self.truncated
    }
}

/// Content-driven decision for whether a nested split APK/archive should be retained or skipped.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SplitRelevance {
    /// Retain because inspected content contains relevant resources, music, native ABI, or nested containers.
    Retain { reasons: Vec<&'static str> },
    /// Skip only after inspecting content and confirming no relevant payload exists.
    Skip { reason: String },
}

impl SplitRelevance {
    pub fn should_retain(&self) -> bool {
        matches!(self, Self::Retain { .. })
    }
}

/// Decide whether a nested split container is relevant based on inspected [`ArchiveSummary`] contents.
///
/// Filename alone is never trusted to skip a split: language- or density-named splits that actually
/// carry resources, music, ARM64 libraries, or further nested containers are still retained.
pub fn classify_split_relevance(summary: &ArchiveSummary, split_name: &str) -> SplitRelevance {
    let mut reasons = Vec::new();
    if summary.resource_count > 0 {
        reasons.push("contains game resources");
    }
    if summary.soundtrack_count > 0 {
        reasons.push("contains soundtrack audio");
    }
    if summary.native_abis.contains(&NativeAbi::Arm64V8a) {
        reasons.push("contains ARM64 native library");
    }
    if !summary.nested_archives.is_empty() {
        reasons.push("contains nested archive container");
    }
    if !reasons.is_empty() {
        return SplitRelevance::Retain { reasons };
    }
    let only_non_arm64 = !summary.native_abis.is_empty();
    let reason = if only_non_arm64 {
        let abis = summary
            .native_abis
            .iter()
            .map(|a| a.token())
            .collect::<Vec<_>>()
            .join(", ");
        format!("Skipped {split_name}: no resources, music, or ARM64 libraries (found only: {abis})")
    } else if summary.total_entries == 0 {
        format!("Skipped {split_name}: archive is empty")
    } else {
        format!(
            "Skipped {split_name}: inspected {} entries; no resources, music, or ARM64 libraries found",
            summary.total_entries
        )
    };
    SplitRelevance::Skip { reason }
}

/// Inspect a seekable ZIP-family reader and produce an [`ArchiveSummary`].
pub fn summarize_zip_reader<R: Read + Seek>(
    mut reader: R,
    file_name_hint: Option<&str>,
    allow_nested_apk: bool,
) -> Result<ArchiveSummary, String> {
    let mut header = [0u8; 264];
    let n = reader
        .read(&mut header)
        .map_err(|e| format!("Failed to read archive header: {e}"))?;
    let signature = classify_signature(&header[..n], file_name_hint);
    reader
        .seek(std::io::SeekFrom::Start(0))
        .map_err(|e| format!("Failed to rewind archive: {e}"))?;

    let mut archive =
        zip::ZipArchive::new(reader).map_err(|e| format!("Invalid or corrupted archive: {e}"))?;

    let mut summary = ArchiveSummary {
        signature,
        total_entries: archive.len(),
        total_uncompressed_bytes: 0,
        resource_count: 0,
        soundtrack_count: 0,
        nested_archives: Vec::new(),
        native_abis: BTreeSet::new(),
        manifests: Vec::new(),
        unsafe_entries: Vec::new(),
        conflicts: Vec::new(),
        unicode_entry_count: 0,
        has_menu_scene: false,
        truncated: archive.len() > MAX_SUMMARY_ENTRIES,
    };

    let limit = archive.len().min(MAX_SUMMARY_ENTRIES);
    let mut tracker = ConflictTracker::default();

    for i in 0..limit {
        let entry = archive
            .by_index(i)
            .map_err(|e| format!("Failed to read archive entry #{i}: {e}"))?;
        let name = entry.name().to_owned();
        if !name.is_ascii() {
            summary.unicode_entry_count += 1;
        }
        summary.total_uncompressed_bytes = summary
            .total_uncompressed_bytes
            .saturating_add(entry.size());

        if entry.is_symlink() {
            summary.unsafe_entries.push((
                name,
                UnsafePathReason::RelativeTraversal("symlink".into()),
            ));
            continue;
        }

        match classify_entry(&name, entry.is_dir(), allow_nested_apk) {
            EntryKind::Directory | EntryKind::Ignored => {}
            EntryKind::Resource { normalized } => {
                if normalized.eq_ignore_ascii_case("resources/menu.scene") {
                    summary.has_menu_scene = true;
                }
                tracker.record(&name, &normalized);
                summary.resource_count += 1;
            }
            EntryKind::Soundtrack { normalized } => {
                tracker.record(&name, &normalized);
                summary.soundtrack_count += 1;
            }
            EntryKind::NativeLibrary { abi, .. } => {
                summary.native_abis.insert(abi);
            }
            EntryKind::NestedArchive { name } => {
                summary.nested_archives.push(name);
            }
            EntryKind::Manifest { name } => {
                summary.manifests.push(name);
            }
            EntryKind::Unsafe(reason) => {
                summary.unsafe_entries.push((name, reason));
            }
        }
    }

    summary.conflicts = tracker.conflicts;
    Ok(summary)
}

/// Optional parsed metadata from a mod or bundle JSON descriptor (`mod.json` / `manifest.json`).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct PackageMetadata {
    pub id: Option<String>,
    pub name: Option<String>,
    pub version: Option<String>,
    pub package_name: Option<String>,
    pub version_code: Option<String>,
    pub split_names: Vec<String>,
}

/// Extract lightweight package metadata fields from JSON text without enforcing a strict schema.
pub fn parse_package_metadata_json(text: &str) -> Result<PackageMetadata, String> {
    let value: serde_json::Value =
        serde_json::from_str(text).map_err(|e| format!("Invalid metadata JSON: {e}"))?;
    let get_str = |key: &str| value.get(key).and_then(|v| v.as_str()).map(str::to_owned);
    let split_names = value
        .get("split_apks")
        .and_then(|v| v.as_array())
        .map(|arr| {
            arr.iter()
                .filter_map(|item| item.get("file").and_then(|f| f.as_str()).map(str::to_owned))
                .collect()
        })
        .unwrap_or_default();
    let field = |names: &[&str]| -> Result<Option<String>,String> {
        let mut found = None;
        for name in names {
            let Some(v) = value.get(name).filter(|v| !v.is_null()) else {continue};
            let val=match v {serde_json::Value::String(s)=>s.trim().to_owned(),serde_json::Value::Number(n)=>n.to_string(),_=>return Err(format!("Invalid field {name}"))};
            if val.is_empty(){continue}
            if val.len()>256 || found.as_ref().is_some_and(|old|old!=&val){return Err(format!("Invalid or conflicting field {name}"))}
            found=Some(val);
        }
        Ok(found)
    };
    Ok(PackageMetadata {
        id: get_str("id"),
        name: get_str("name"),
        version: field(&["release_version","version_name","versionName"])?.or(field(&["version"])?),
        version_code: field(&["versioncode","version_code","versionCode"])?,
        package_name: field(&["package_name","packageName","pname"])?,
        split_names,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Cursor, Write};
    use zip::write::SimpleFileOptions;

    fn make_synthetic_zip(entries: &[(&str, &[u8])]) -> Vec<u8> {
        let buf = Cursor::new(Vec::new());
        let mut writer = zip::ZipWriter::new(buf);
        let opts = SimpleFileOptions::default();
        for (name, data) in entries {
            writer.start_file(*name, opts).unwrap();
            writer.write_all(data).unwrap();
        }
        writer.finish().unwrap().into_inner()
    }

    #[test]
    fn signature_classification_detects_formats() {
        assert_eq!(
            classify_signature(&[0x50, 0x4B, 0x03, 0x04, 0, 0], Some("game.apk")),
            ArchiveSignature::Apk
        );
        assert_eq!(
            classify_signature(&[0x50, 0x4B, 0x03, 0x04, 0, 0], Some("bundle.apkm")),
            ArchiveSignature::SplitBundle
        );
        assert_eq!(
            classify_signature(&[0x50, 0x4B, 0x03, 0x04, 0, 0], Some("pack.xapk")),
            ArchiveSignature::SplitBundle
        );
        assert_eq!(
            classify_signature(&[0x50, 0x4B, 0x03, 0x04, 0, 0], Some("mod.zip")),
            ArchiveSignature::Zip
        );
        assert_eq!(
            classify_signature(&[0x7F, b'E', b'L', b'F', 2, 1], Some("libswordigo.so")),
            ArchiveSignature::Elf
        );
        assert_eq!(
            classify_signature(&[0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C], None),
            ArchiveSignature::SevenZ
        );
        assert_eq!(
            classify_signature(&[0x52, 0x61, 0x72, 0x21, 0x1A, 0x07], None),
            ArchiveSignature::Rar
        );
        assert_eq!(
            classify_signature(&[0x1F, 0x8B, 0x08], None),
            ArchiveSignature::Gzip
        );
        assert_eq!(classify_signature(&[b'M', b'Z', 0, 0], None), ArchiveSignature::Pe);
        assert_eq!(classify_signature(&[0x00, 0x01], None), ArchiveSignature::Unknown);
    }

    #[test]
    fn safe_path_rejects_traversal_and_windows_reserved_names() {
        assert!(validate_safe_path("assets/resources/menu.scene").is_ok());
        assert!(validate_safe_path("assets/resources/café_日本語.txt").is_ok());
        assert!(validate_safe_path("../evil.txt").is_err());
        assert!(validate_safe_path("assets\\resources\\a").is_err());
        assert!(validate_safe_path("C:/windows/system32").is_err());
        assert!(validate_safe_path("resources/CON.scene").is_err());
        assert!(validate_safe_path("resources/LPT¹.dat").is_err());
        assert!(validate_safe_path("resources/trailing./file").is_err());
        assert!(validate_safe_path("resources/space /file").is_err());
        assert!(validate_safe_path("resources//double").is_err());
        assert!(validate_safe_path("a\0b").is_err());
        let long = "a".repeat(MAX_ARCHIVE_PATH_LEN + 1);
        assert!(matches!(
            validate_safe_path(&long).unwrap_err().reason,
            UnsafePathReason::TooLong { .. }
        ));
    }

    #[test]
    fn elf_and_path_abi_detection() {
        let mut arm64 = [0u8; 20];
        arm64[..4].copy_from_slice(b"\x7FELF");
        arm64[4] = 2; // 64-bit
        arm64[5] = 1; // LE
        arm64[18..20].copy_from_slice(&183u16.to_le_bytes()); // EM_AARCH64
        assert_eq!(abi_from_elf_header(&arm64), Some(NativeAbi::Arm64V8a));

        let mut arm32 = arm64;
        arm32[4] = 1;
        arm32[18..20].copy_from_slice(&40u16.to_le_bytes());
        assert_eq!(abi_from_elf_header(&arm32), Some(NativeAbi::ArmeabiV7a));

        assert_eq!(abi_from_elf_header(b"\x7FELF"), None);
        assert_eq!(
            abi_from_path("lib/arm64-v8a/libswordigo.so"),
            Some(NativeAbi::Arm64V8a)
        );
        assert_eq!(
            abi_from_path("lib/x86_64/libtest.so"),
            Some(NativeAbi::X86_64)
        );
    }

    #[test]
    fn soundtrack_and_resource_normalization() {
        assert_eq!(
            normalize_resource_candidate("assets/resources/menu.scene").as_deref(),
            Some("resources/menu.scene")
        );
        assert_eq!(
            normalize_soundtrack_candidate("res/raw/music_over-world.ogg").as_deref(),
            Some("music/over_world.ogg")
        );
        assert_eq!(
            normalize_soundtrack_candidate("assets/music/boss-theme.mp3").as_deref(),
            Some("music/boss_theme.mp3")
        );
        assert_eq!(normalize_soundtrack_candidate("music/nested/a.mp3"), None);
        assert_eq!(normalize_soundtrack_candidate("music/track.wav"), None);
    }

    #[test]
    fn synthetic_bundle_unicode_and_conflict_summary() {
        let bytes = make_synthetic_zip(&[
            ("assets/resources/menu.scene", b"scene"),
            ("assets/resources/Menu.scene", b"dup"),
            ("assets/resources/剣_über.txt", b"unicode"),
            ("res/raw/music_main-theme.ogg", b"ogg"),
            ("lib/arm64-v8a/libswordigo.so", b"\x7FELF"),
            ("split_config.arm64_v8a.apk", b"nested"),
            ("manifest.json", br#"{"package_name":"com.touchfoo.swordigo"}"#),
        ]);
        let summary = summarize_zip_reader(Cursor::new(bytes), Some("game.xapk"), true).unwrap();
        assert_eq!(summary.signature, ArchiveSignature::SplitBundle);
        assert!(summary.has_menu_scene);
        assert!(summary.has_game_assets());
        assert!(summary.has_stock_arm64_hint());
        assert_eq!(summary.resource_count, 3);
        assert_eq!(summary.soundtrack_count, 1);
        assert_eq!(summary.unicode_entry_count, 1);
        assert_eq!(summary.nested_archives, vec!["split_config.arm64_v8a.apk"]);
        assert_eq!(summary.conflicts.len(), 1);
        assert!(!summary.is_clean());
    }

    #[test]
    fn malformed_archive_returns_error() {
        let bad = b"not a zip archive at all";
        let err = summarize_zip_reader(Cursor::new(bad), Some("broken.apk"), true).unwrap_err();
        assert!(err.contains("Invalid or corrupted archive"));
    }

    #[test]
    fn metadata_json_parsing_handles_xapk_manifest() {
        let meta = parse_package_metadata_json(
            r#"{
                "package_name": "com.touchfoo.swordigo",
                "version_name": "1.4.13",
                "split_apks": [{"file": "base.apk"}, {"file": "config.arm64_v8a.apk"}]
            }"#,
        )
        .unwrap();
        assert_eq!(meta.package_name.as_deref(), Some("com.touchfoo.swordigo"));
        assert_eq!(meta.version.as_deref(), Some("1.4.13"));
        assert_eq!(meta.split_names, vec!["base.apk", "config.arm64_v8a.apk"]);
    }

    #[test]
    fn split_relevance_uses_content_not_filename() {
        // Misleading language-named split that actually contains a soundtrack MUST be retained.
        let music_in_lang_split = make_synthetic_zip(&[("res/raw/music_cave.ogg", b"ogg")]);
        let s1 = summarize_zip_reader(
            Cursor::new(music_in_lang_split),
            Some("split_config.en.apk"),
            true,
        )
        .unwrap();
        let rel1 = classify_split_relevance(&s1, "split_config.en.apk");
        assert!(rel1.should_retain());

        // ARM64-bearing split MUST be retained.
        let arm64_split = make_synthetic_zip(&[("lib/arm64-v8a/libswordigo.so", b"\x7FELF")]);
        let s2 = summarize_zip_reader(
            Cursor::new(arm64_split),
            Some("split_config.arm64_v8a.apk"),
            true,
        )
        .unwrap();
        assert!(classify_split_relevance(&s2, "split_config.arm64_v8a.apk").should_retain());

        // Language-only split with only localized string tables is skipped with an explicit reason.
        let lang_only = make_synthetic_zip(&[
            ("AndroidManifest.xml", b"xml"),
            ("resources.arsc", b"arsc"),
        ]);
        let s3 = summarize_zip_reader(
            Cursor::new(lang_only),
            Some("split_config.fr.apk"),
            true,
        )
        .unwrap();
        match classify_split_relevance(&s3, "split_config.fr.apk") {
            SplitRelevance::Skip { reason } => {
                assert!(reason.contains("split_config.fr.apk"));
                assert!(reason.contains("2 entries"));
            }
            SplitRelevance::Retain { .. } => panic!("expected skip for language-only split"),
        }

        // Non-ARM64 ABI-only split is skipped with ABI detail reported.
        let x86_only = make_synthetic_zip(&[("lib/x86/libswordigo.so", b"\x7FELF")]);
        let s4 =
            summarize_zip_reader(Cursor::new(x86_only), Some("split_config.x86.apk"), true)
                .unwrap();
        match classify_split_relevance(&s4, "split_config.x86.apk") {
            SplitRelevance::Skip { reason } => assert!(reason.contains("x86")),
            SplitRelevance::Retain { .. } => panic!("expected skip for x86-only split"),
        }
    }

    #[test]
    fn windows_reserved_com_lpt_and_unicode_paths() {
        for bad in [
            "resources/COM1",
            "resources/COM9.txt",
            "resources/LPT0",
            "resources/lpt3.dat",
            "resources/CONIN$.txt",
            "resources/CONOUT$",
            "resources/AUX",
            "resources/PRN",
            "resources/NUL.scene",
        ] {
            assert!(validate_safe_path(bad).is_err(), "expected error for {bad}");
        }
        // Legitimate Unicode game resource names MUST pass.
        for ok in [
            "assets/resources/தமிழ்_நிலை.scene",
            "assets/resources/日本語テスト.png",
            "assets/resources/café_résumé.txt",
            "assets/resources/sword_⚔.scl",
        ] {
            assert!(validate_safe_path(ok).is_ok(), "expected ok for {ok}");
        }
    }
}
