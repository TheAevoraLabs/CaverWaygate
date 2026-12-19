// SPDX-License-Identifier: GPL-3.0-only
//! File-backed ELF64 load image. Does not resolve imports or execute code.
use crate::Result;

const PT_LOAD: u32 = 1;
const PT_DYNAMIC: u32 = 2;
const PF_X: u32 = 1;
const PF_W: u32 = 2;
const RELATIVE: u64 = 1027; // R_AARCH64_RELATIVE
const IMAGE_LIMIT: u64 = 64 << 20;

#[derive(Clone, Copy)]
struct Segment {
    kind: u32,
    flags: u32,
    offset: u64,
    address: u64,
    file_len: u64,
    mem_len: u64,
    align: u64,
}

pub(crate) struct Image {
    pub(crate) bytes: Vec<u8>,
    pub(crate) load_segments: usize,
    pub(crate) relatives: usize,
    pub(crate) local_symbols: usize,
    pub(crate) imports_pending: usize,
    pub(crate) imports: std::collections::BTreeSet<String>,
    loads: Vec<Segment>,
    pub(crate) fixups: Vec<Fixup>,
    pub(crate) initializers: Vec<u64>,
    pub(crate) base: u64,
    pub(crate) needed: Vec<String>,
    soname: String,
    pub(crate) exports: Vec<PluginExport>,
}

pub(crate) struct PluginExport {
    pub(crate) name: String,
    pub(crate) address: u64,
    pub(crate) size: u64,
    pub(crate) kind: u8,
}

pub(crate) struct Fixup {
    pub(crate) address: u64,
    pub(crate) name: String,
    pub(crate) addend: i64,
    pub(crate) kind: u32,
    pub(crate) symbol_type: u8,
    pub(crate) weak: bool,
}

struct SymbolRow<'a> {
    table: &'static str, index: usize, name: &'a str, section: u16,
    binding: u8, kind: u8, visibility: u8, offset: u64, size: u64,
}

fn symbol_rows(file: &[u8], all_tables: bool, mut emit: impl FnMut(SymbolRow<'_>) -> Result<()>) -> Result<()> {
    let shoff=u64_at(file,40)?;
    let shnum=u64::from(u16_at(file,60)?);
    if u16_at(file,58)? != 64 || !(1..=4096).contains(&shnum) {
        return Err("ELF has no supported section table".into());
    }
    let headers=range(file,shoff,shnum*64)?;
    for header in headers.chunks_exact(64) {
        let table=match u32_at(header,4)? {
            11=>".dynsym",
            2 if all_tables=>".symtab",
            _=>continue,
        };
        if u64_at(header,56)? != 24 { return Err("Bad ELF symbol stride".into()); }
        let name_header=range(headers,u64::from(u32_at(header,40)?)*64,64)?;
        if u32_at(name_header,4)?!=3 { return Err("Bad symbol string section".into()); }
        let names=range(file,u64_at(name_header,24)?,u64_at(name_header,32)?)?;
        let symbols=range(file,u64_at(header,24)?,u64_at(header,32)?)?;
        if symbols.len()%24!=0 { return Err("Truncated ELF symbol table".into()); }
        for (index,symbol) in symbols.chunks_exact(24).enumerate() {
            let tail=names.get(usize::try_from(u32_at(symbol,0)?)? ..).ok_or("Bad symbol name offset")?;
            let end=tail.iter().position(|b| *b==0).ok_or("Unterminated symbol name")?;
            let name=std::str::from_utf8(&tail[..end])?;
            emit(SymbolRow{table,index,name,section:u16_at(symbol,6)?,kind:symbol[4]&15,
                binding:symbol[4]>>4,visibility:symbol[5]&3,offset:u64_at(symbol,8)?,size:u64_at(symbol,16)?})?;
        }
    }
    Ok(())
}

impl Image {
    pub(crate) fn valid_index_export(&self,kind:u8,offset:u64,size:u64)->bool {
        matches!(kind,1|2) && (kind!=2 || offset%4==0) && self.loads.iter().any(|s|
            s.flags&4!=0 && (kind!=2 || s.flags&PF_X!=0) &&
            includes(s.address,s.mem_len,offset,size.max(if kind==2 {4} else {1})))
    }
    fn mapped_export(&self,row:&SymbolRow<'_>) -> bool {
        !row.name.is_empty() && row.name.len()<=1024 && row.section!=0 && row.section<0xff00 &&
            matches!(row.binding,1|2) && matches!(row.visibility,0|3) &&
            self.valid_index_export(row.kind,row.offset,row.size)
    }

    /// A checked ELF export is either a typed function or a data object.
    /// Only actual plug-ins append an optional mod_init initializer.
    pub(crate) fn collect_exports(&mut self, file: &[u8], stock: bool) -> Result<()> {
        let mut exports=Vec::new();
        let mut mod_init=None;
        symbol_rows(file,false,|row|{
            if row.name.is_empty() || row.section==0 || !matches!(row.binding,1|2) ||
                !matches!(row.kind,1|2) || !matches!(row.visibility,0|3) { return Ok(()); }
            if !self.mapped_export(&row) {
                if stock { return Ok(()); } // Retained in the audit inventory, not executable linkage.
                return Err("Plugin export is outside the expected guest segment".into());
            }
            if exports.len()>=32768 { return Err("Too many guest exports".into()); }
            let address=self.base.checked_add(row.offset).ok_or("Guest export address overflow")?;
            if !stock && row.name=="mod_init" && (row.kind!=2 || mod_init.replace(address).is_some()) {
                return Err("Invalid or ambiguous plugin mod_init symbol".into());
            }
            exports.push(PluginExport{name:row.name.to_owned(),address,size:row.size,kind:row.kind});
            Ok(())
        })?;
        if let Some(entry)=mod_init { self.initializers.push(entry); }
        self.exports=exports;
        Ok(())
    }

    pub(crate) fn write_symbol_inventory(&self,file:&[u8],sha:&str,build:&str,out:&mut impl std::io::Write) -> Result<()> {
        writeln!(out,"# sha256={sha} bytes={} build_id={build}",file.len())?;
        writeln!(out,"table\tindex\tname\tvalue\tsize\ttype\tbinding\tvisibility\tsection\truntime_export")?;
        symbol_rows(file,true,|row|{
            let escaped=row.name.replace('\\',"\\\\").replace('\t',"\\t").replace('\r',"\\r").replace('\n',"\\n");
            writeln!(out,"{}\t{}\t{}\t{:x}\t{}\t{}\t{}\t{}\t{}\t{}",row.table,row.index,escaped,
                row.offset,row.size,row.kind,row.binding,row.visibility,row.section,
                u8::from(row.table==".dynsym" && self.mapped_export(&row)))?;
            Ok(())
        })
    }

    /// Internal little-endian protocol for the isolated Swordfare runner.
    /// Guest memory addresses are never interpreted as host pointers.
    pub(crate) fn write_stock_plan(&self,output:&mut impl std::io::Write,sha:&str,build:&str,file_size:u64) -> Result<()> {
        self.write(output,Some("libswordigo.so"),Some((sha,build,file_size)),false)
    }

    pub(crate) fn write_experimental_plan(&self,output:&mut impl std::io::Write) -> Result<()> {
        self.write(output,Some("experimental.so"),None,true)
    }

    pub(crate) fn write_plugin_plan(&self,output:&mut impl std::io::Write,name:&str) -> Result<()> {
        if name.is_empty() || name.len()>240 || name.contains(['/', '\\', '\0']) {
            return Err("Invalid guest plugin basename".into());
        }
        self.write(output,Some(name),None,false)
    }

    fn write(&self,output:&mut impl std::io::Write,plugin:Option<&str>, stock:Option<(&str,&str,u64)>, experimental:bool) -> Result<()> {
        fn integer(out: &mut impl std::io::Write, value: u64) -> Result<()> {
            out.write_all(&value.to_le_bytes())?;
            Ok(())
        }
        fn name(out: &mut impl std::io::Write, value: &str) -> Result<()> {
            integer(out, value.len() as u64)?;
            out.write_all(value.as_bytes())?;
            Ok(())
        }

        output.write_all(if experimental {b"SWFPLAN4"} else if stock.is_some(){b"SWFPLAN3"}else{b"SWFPLAN2"})?;
        integer(output, self.base)?;
        integer(output, self.loads.len() as u64)?;
        integer(output, self.fixups.len() as u64)?;
        integer(output, self.initializers.len() as u64)?;
        for seg in &self.loads {
            integer(output, self.base + seg.address)?;
            integer(output, seg.mem_len)?;
            integer(output, seg.flags.into())?;
            output.write_all(range(&self.bytes, seg.address, seg.mem_len)?)?;
        }
        for fixup in &self.fixups {
            integer(output, fixup.address)?;
            integer(output, fixup.addend as u64)?;
            integer(output, fixup.kind.into())?;
            integer(output, fixup.symbol_type.into())?;
            integer(output, u64::from(fixup.weak))?;
            name(output, &fixup.name)?;
        }
        for initializer in &self.initializers {
            integer(output, *initializer)?;
        }
        if let Some(basename)=plugin {
            name(output,basename)?;
            name(output,if self.soname.is_empty(){basename}else{&self.soname})?;
            integer(output,self.needed.len() as u64)?;
            for needed in &self.needed { name(output,needed)?; }
            integer(output,self.exports.len() as u64)?;
            for export in &self.exports {
                name(output,&export.name)?;
                integer(output,export.address)?;
                integer(output,export.size)?;
                integer(output,export.kind.into())?;
            }
        }
        if let Some((sha,build,file_size))=stock {
            name(output,sha)?;
            name(output,build)?;
            integer(output,file_size)?;
        }
        Ok(())
    }

    // Build-49-only probe; caller must verify the complete image fingerprint.
    pub(crate) fn vector2_probe(&self) -> Result<&[u8]> {
        const PC: u64 = 0x53988c;
        if !self.loads.iter().any(|s|
            s.flags & PF_X != 0 && includes(s.address, s.file_len, PC, 12)) {
            return Err("Vector2 probe is not backed by an executable ELF segment".into());
        }
        range(&self.bytes, PC, 12)
    }
}

fn range(bytes: &[u8], start: u64, len: u64) -> Result<&[u8]> {
    let end = start.checked_add(len).ok_or("ELF range overflow")?;
    bytes
        .get(usize::try_from(start)?..usize::try_from(end)?)
        .ok_or_else(|| "ELF range exceeds image".into())
}

fn u16_at(b: &[u8], off: u64) -> Result<u16> {
    Ok(u16::from_le_bytes(range(b, off, 2)?.try_into()?))
}

fn u32_at(b: &[u8], off: u64) -> Result<u32> {
    Ok(u32::from_le_bytes(range(b, off, 4)?.try_into()?))
}

fn u64_at(b: &[u8], off: u64) -> Result<u64> {
    Ok(u64::from_le_bytes(range(b, off, 8)?.try_into()?))
}

fn includes(start: u64, len: u64, addr: u64, size: u64) -> bool {
    addr.checked_sub(start)
        .and_then(|offset| offset.checked_add(size))
        .is_some_and(|end| end <= len)
}

fn file_range<'a>(file: &'a [u8], loads: &[Segment], addr: u64, len: u64) -> Result<&'a [u8]> {
    let seg = loads.iter()
        .find(|s| includes(s.address, s.file_len, addr, len))
        .ok_or("Dynamic address is not file-backed")?;
    range(file, seg.offset + (addr - seg.address), len)
}

pub(crate) fn load(file: &[u8], base: u64) -> Result<Image> {
    crate::validate_elf(file)?;
    let phoff = u64_at(file, 32)?;
    let phnum = u64::from(u16_at(file, 56)?);
    if u16_at(file, 52)? != 64 || u16_at(file, 54)? != 56 || !(1..=128).contains(&phnum) {
        return Err("Unsupported ELF program header geometry".into());
    }

    let mut loads: Vec<Segment> = Vec::new();
    let mut dynamic = None;
    for ph in range(file, phoff, phnum * 56)?.chunks_exact(56) {
        let s = Segment {
            kind: u32_at(ph, 0)?,
            flags: u32_at(ph, 4)?,
            offset: u64_at(ph, 8)?,
            address: u64_at(ph, 16)?,
            file_len: u64_at(ph, 32)?,
            mem_len: u64_at(ph, 40)?,
            align: u64_at(ph, 48)?,
        };
        match s.kind {
            PT_LOAD => {
                let end = s.address.checked_add(s.mem_len).ok_or("ELF memory overflow")?;
                if s.file_len > s.mem_len || end > IMAGE_LIMIT || s.mem_len == 0 {
                    return Err("Invalid or oversized ELF load segment".into());
                }
                if s.align > 1 && (!s.align.is_power_of_two() ||
                    s.address % s.align != s.offset % s.align || base % s.align != 0) {
                    return Err("Misaligned ELF load segment".into());
                }
                if loads.iter().any(|p| s.address < p.address + p.mem_len && p.address < end) {
                    return Err("Overlapping ELF load segments".into());
                }
                range(file, s.offset, s.file_len)?;
                loads.push(s);
            }
            PT_DYNAMIC if dynamic.is_none() => dynamic = Some(s),
            PT_DYNAMIC => return Err("Duplicate ELF dynamic segment".into()),
            _ => {}
        }
    }
    let image_len = loads.iter().map(|s| s.address + s.mem_len).max().ok_or("No load segments")?;
    base.checked_add(image_len).ok_or("Guest address space overflow")?;
    let mut bytes = vec![0; usize::try_from(image_len)?];
    for s in &loads {
        let start = usize::try_from(s.address)?;
        let length = usize::try_from(s.file_len)?;
        bytes[start..start + length].copy_from_slice(range(file, s.offset, s.file_len)?);
    }

    let dynamic = dynamic.ok_or("No PT_DYNAMIC")?;
    if dynamic.file_len % 16 != 0 {
        return Err("Invalid ELF dynamic entry size".into());
    }
    let mut tags = std::collections::BTreeMap::new();
    let mut needed_offsets = Vec::new();
    let mut ended = false;
    for entry in file_range(file, &loads, dynamic.address, dynamic.file_len)?.chunks_exact(16) {
        let tag = u64_at(entry, 0)?;
        let val = u64_at(entry, 8)?;
        match tag {
            0 => { ended = true; break; }
            1 => needed_offsets.push(val),
            0x6000_000f | 0x6000_0010 | 0x6000_0011 | 0x6000_0012 | 35 | 36 | 37 =>
                return Err("Packed Android or RELR relocations are not supported".into()),
            2 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 14 | 20 | 23 | 25 | 27 => {
                if tags.insert(tag, val).is_some() {
                    return Err("Duplicate ELF dynamic metadata".into());
                }
            }
            _ => {}
        }
    }
    if !ended {
        return Err("Unterminated ELF dynamic table".into());
    }
    let tag = |n| tags.get(&n).copied().ok_or("Missing ELF dynamic metadata");
    let strings = file_range(file, &loads, tag(5)?, tag(10)?)?;
    let mut needed = Vec::new();
    for offset in needed_offsets {
        let tail = strings.get(usize::try_from(offset)?..).ok_or("Bad DT_NEEDED offset")?;
        let end = tail.iter().position(|b| *b == 0).ok_or("Unterminated DT_NEEDED")?;
        needed.push(std::str::from_utf8(&tail[..end])?.to_owned());
    }
    let soname=match tags.get(&14) {
        Some(&offset)=>{
            let tail=strings.get(usize::try_from(offset)?..).ok_or("Bad DT_SONAME offset")?;
            let end=tail.iter().position(|b| *b==0).ok_or("Unterminated DT_SONAME")?;
            std::str::from_utf8(&tail[..end])?.to_owned()
        }
        None=>String::new(),
    };
    let mut tables = Vec::new();
    for (address_key,size_key) in [(7,8),(23,2)] {
        match (tags.get(&address_key),tags.get(&size_key)) {
            (Some(&address),Some(&size)) if size%24 == 0 => tables.push((address,size)),
            (None,None) => {}
            _ => return Err("Expected standard AArch64 RELA tables".into()),
        }
    }
    if (tags.contains_key(&7) && tag(9)? != 24) ||
        (tags.contains_key(&23) && tag(20)? != 7) || tag(11)? != 24 {
        return Err("Expected standard AArch64 RELA tables".into());
    }

    let symtab = tag(6)?;
    let mut relatives = 0;
    let mut local_symbols = 0;
    let mut imports = std::collections::BTreeSet::new();
    let mut fixups = Vec::new();
    let mut imports_pending = 0;
    for (addr, len) in tables {
        for entry in file_range(file, &loads, addr, len)?.chunks_exact(24) {
            let dest = u64_at(entry, 0)?;
            let info = u64_at(entry, 8)?;
            if !loads.iter().any(|s| s.flags & PF_W != 0 && includes(s.address, s.mem_len, dest, 8)) {
                return Err("Relocation target is outside writable guest segments".into());
            }
            let addend = u64_at(entry, 16)? as i64;
            let kind = info & 0xffff_ffff;
            let symbol_index = info >> 32;
            let value = match (kind, symbol_index) {
                (RELATIVE, 0) => {
                    relatives += 1;
                    base.checked_add_signed(addend)
                }
                // ABS64, GLOB_DAT, JUMP_SLOT for the fingerprinted image.
                (257 | 1025 | 1026, index) if index != 0 => {
                    let offset = symtab.checked_add(index * 24).ok_or("ELF symbol offset overflow")?;
                    let symbol = file_range(file, &loads, offset, 24)?;
                    let section = u16_at(symbol, 6)?;
                    if section == 0 {
                        let name = usize::try_from(u32_at(symbol, 0)?)?;
                        let tail = strings.get(name..).ok_or("Bad imported symbol name offset")?;
                        let end = tail.iter().position(|b| *b == 0).ok_or("Unterminated import name")?;
                        if end == 0 {
                            return Err("Empty imported symbol name".into());
                        }
                        let name = std::str::from_utf8(&tail[..end])?.to_owned();
                        imports.insert(name.clone());
                        imports_pending += 1;
                        fixups.push(Fixup {
                            address: base + dest,
                            name,
                            addend,
                            kind: u32::try_from(kind)?,
                            symbol_type: symbol[4] & 0xf,
                            weak: symbol[4] >> 4 == 2,
                        });
                        continue;
                    }
                    if section >= 0xff00 || symbol[4] & 0xf == 10 {
                        return Err("Unsupported special ELF symbol".into());
                    }
                    let symbol_address = u64_at(symbol, 8)?;
                    local_symbols += 1;
                    base.checked_add(symbol_address).and_then(|n| n.checked_add_signed(addend))
                }
                _ => return Err(format!("Unsupported AArch64 relocation: {kind}").into()),
            }.ok_or("Guest relocation overflow")?;
            let dest = usize::try_from(dest)?;
            bytes[dest..dest + 8].copy_from_slice(&value.to_le_bytes());
        }
    }
    let mut initializers = Vec::new();
    let mut add_initializer = |address: u64| -> Result<()> {
        if address == 0 || address == u64::MAX {
            return Ok(());
        }
        let offset = address.checked_sub(base).ok_or("Initializer is outside the guest")?;
        if offset % 4 != 0 || !loads.iter().any(|s|
            s.flags & PF_X != 0 && includes(s.address, s.file_len, offset, 4)) {
            return Err("Initializer is not a guest instruction address".into());
        }
        initializers.push(address);
        Ok(())
    };
    if let Some(init) = tags.get(&12) {
        if *init != 0 {
            add_initializer(base.checked_add(*init).ok_or("Initializer overflows")?)?;
        }
    }
    match (tags.get(&25), tags.get(&27)) {
        (Some(&address), Some(&length)) if length % 8 == 0 => {
            file_range(file, &loads, address, length)?;
            for words in range(&bytes, address, length)?.chunks_exact(8) {
                add_initializer(u64_at(words, 0)?)?;
            }
        }
        (None, None) => {}
        _ => return Err("Invalid ELF initializer array".into()),
    }
    Ok(Image { bytes, load_segments: loads.len(), relatives, local_symbols, imports_pending, imports, needed, soname, exports: Vec::new(), loads, fixups, initializers, base })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn put(file: &mut [u8], off: usize, value: u64) {
        file[off..off + 8].copy_from_slice(&value.to_le_bytes());
    }

    fn fixture() -> Vec<u8> {
        let mut f = vec![0; 0x500];
        f[..7].copy_from_slice(b"\x7fELF\x02\x01\x01");
        f[16..24].copy_from_slice(&[3, 0, 183, 0, 1, 0, 0, 0]);
        put(&mut f, 32, 64);
        f[52..58].copy_from_slice(&[64, 0, 56, 0, 2, 0]);
        // One synthetic RW load span and one PT_DYNAMIC inside it.
        put(&mut f, 64, 1 | (6 << 32));
        put(&mut f, 96, 0x500);
        put(&mut f, 104, 0x600);
        put(&mut f, 112, 0x1000);
        put(&mut f, 120, 2);
        put(&mut f, 128, 0x100);
        put(&mut f, 136, 0x100);
        let tags = [(1, 1), (2, 0), (5, 0x200), (6, 0x280), (7, 0x300),
                    (8, 72), (9, 24), (10, 20), (11, 24), (20, 7), (23, 0x348), (0, 0)];
        put(&mut f, 152, (tags.len() * 16) as u64);
        put(&mut f, 160, (tags.len() * 16) as u64);
        for (i, (tag, val)) in tags.into_iter().enumerate() {
            put(&mut f, 0x100 + 16 * i, tag);
            put(&mut f, 0x108 + 16 * i, val);
        }
        f[0x200..0x20f].copy_from_slice(b"\0libx.so\0thing\0");
        // Symbol 1 is local; symbol 2 is undefined and names “thing”.
        f[0x280 + 24 + 6] = 1;
        put(&mut f, 0x280 + 24 + 8, 0x400);
        put(&mut f, 0x280 + 48, 9);
        for (i, (dest, info, value)) in
            [(0x400, RELATIVE, 0x450), (0x408, (1 << 32) | 257, 8),
             (0x410, (2 << 32) | 1025, 0)].into_iter().enumerate() {
            put(&mut f, 0x300 + 24 * i, dest);
            put(&mut f, 0x308 + 24 * i, info);
            put(&mut f, 0x310 + 24 * i, value);
        }
        f
    }

    #[test]
    fn maps_zeros_relocates_and_records_undefined_import() {
        let mapped = load(&fixture(), 0x10000).unwrap();
        assert_eq!(mapped.load_segments, 1);
        assert_eq!(mapped.needed, ["libx.so"]);
        assert_eq!(mapped.relatives, 1);
        assert_eq!(mapped.local_symbols, 1);
        assert_eq!(mapped.imports_pending, 1);
        assert_eq!(mapped.fixups[0].address, 0x10410);
        assert_eq!(mapped.fixups[0].kind, 1025);
        assert_eq!(mapped.fixups[0].name, "thing");
        assert!(!mapped.fixups[0].weak);
        let mut plan = Vec::new();
        mapped.write_stock_plan(&mut plan,&"0".repeat(64),&"1".repeat(40),0x500).unwrap();
        assert_eq!(&plan[..8], b"SWFPLAN3");
        assert_eq!(u64_at(&plan, 24).unwrap(), 1);
        assert_eq!(mapped.imports.into_iter().collect::<Vec<_>>(), ["thing"]);
        assert_eq!(u64_at(&mapped.bytes, 0x400).unwrap(), 0x10450);
        assert_eq!(u64_at(&mapped.bytes, 0x408).unwrap(), 0x10408);
        assert_eq!(u64_at(&mapped.bytes, 0x410).unwrap(), 0);
        assert_eq!(&mapped.bytes[0x500..], &[0; 0x100]);
    }

    #[test]
    fn rejects_non_writable_and_outside_relocation_targets() {
        let mut f = fixture();
        put(&mut f, 64, 1 | (5 << 32));
        assert!(load(&f, 0x10000).err().is_some_and(|e| e.to_string().contains("writable")));
        let mut f = fixture();
        put(&mut f, 0x300, 0x5fc);
        assert!(load(&f, 0x10000).err().is_some_and(|e| e.to_string().contains("writable")));
    }

}
