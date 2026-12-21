// SPDX-License-Identifier: GPL-3.0-only
//! Bound directory allocation before zip indexes entries by name. Check raw
//! counts too, since a name-indexed view can hide duplicate entries.
use crate::library::Result;
use std::{
    collections::HashSet,
    io::{Read, Seek, SeekFrom},
};
fn short(bytes: &[u8], at: usize) -> usize {
    u16::from_le_bytes(bytes[at..at + 2].try_into().unwrap()) as usize
}
fn long(bytes: &[u8], at: usize) -> u64 {
    u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap()) as u64
}
pub fn open<R: Read + Seek>(mut source: R, limit: usize) -> Result<zip::ZipArchive<R>> {
    let length = source.seek(SeekFrom::End(0))?;
    let mut tail = vec![0; length.min(65557) as usize];
    source.seek(SeekFrom::End(-(tail.len() as i64)))?;
    source.read_exact(&mut tail)?;
    let end = tail
        .windows(22)
        .enumerate()
        .rev()
        .find(|(i, h)| h.starts_with(b"PK\x05\x06") && i + 22 + short(h, 20) == tail.len())
        .ok_or("Invalid ZIP directory")?
        .0;
    let h = &tail[end..];
    let count = short(h, 10);
    let size = long(h, 12);
    let offset = long(h, 16);
    if count > limit
        || count == 65535
        || long(h, 4) != 0
        || short(h, 8) != count
        || size > 16 << 20
        || offset + size != length - h.len() as u64
    {
        return Err("Unsupported or excessive ZIP directory".into());
    }
    source.seek(SeekFrom::Start(offset))?;
    let mut directory = vec![0; size as usize];
    source.read_exact(&mut directory)?;
    let mut rest = directory.as_slice();
    let mut names = HashSet::new();
    let mut spans = Vec::new();
    for _ in 0..count {
        if rest.len() < 46 || !rest.starts_with(b"PK\x01\x02") {
            return Err("Invalid ZIP entry".into());
        }
        let n = short(rest, 28);
        let len = 46 + n + short(rest, 30) + short(rest, 32);
        if n > 512 || len > rest.len() || short(rest, 34) != 0 || short(rest, 8) & 1 != 0 {
            return Err("Invalid or encrypted ZIP entry".into());
        }
        let name = std::str::from_utf8(&rest[46..46 + n])?;
        crate::assets::safe_path(name)?;
        if !names.insert(name.trim_end_matches('/').to_lowercase()) {
            return Err("Duplicate ZIP entry".into());
        }
        let start = long(rest, 42);
        let compressed = long(rest, 20);
        let size = long(rest, 24);
        if start + 30 > offset
            || (size > 0 && compressed == 0)
            || (short(rest, 10) == 0 && compressed != size)
            || size == u32::MAX as u64
        {
            return Err("Invalid ZIP length".into());
        }
        source.seek(SeekFrom::Start(start))?;
        let mut local = [0; 30];
        source.read_exact(&mut local)?;
        let mut bytes = [0; 512];
        source.read_exact(&mut bytes[..n])?;
        let stop = start + 30 + n as u64 + short(&local, 28) as u64 + compressed;
        if !local.starts_with(b"PK\x03\x04")
            || short(&local, 26) != n
            || &bytes[..n] != name.as_bytes()
            || short(&local, 8) != short(rest, 10)
            || stop > offset
        {
            return Err("Inconsistent ZIP header".into());
        }
        spans.push((start, stop));
        rest = &rest[len..];
    }
    spans.sort_unstable();
    if !rest.is_empty() || spans.windows(2).any(|pair| pair[0].1 > pair[1].0) {
        return Err("Invalid ZIP ranges".into());
    }
    source.rewind()?;
    let zip = zip::ZipArchive::new(source)?;
    if zip.len() != count {
        return Err("Inconsistent ZIP count".into());
    }
    Ok(zip)
}
