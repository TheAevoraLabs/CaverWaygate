// SPDX-License-Identifier: GPL-3.0-only
use crate::{Result,elf::{Image,PluginExport}};
use sha2::{Digest,Sha256};
use std::io::{Cursor,Read,Write};

pub(crate) const EMBEDDED:&[u8]=include_bytes!(concat!(env!("OUT_DIR"),"/stock.idx"));
const LIMIT:u64=8<<20;
const SCHEMA:&str="SWFIDX1";
const ABI:&str="ELF64-LE-AARCH64";

fn range(b:&[u8],i:usize,n:usize)->Result<&[u8]> {
    b.get(i..i.checked_add(n).ok_or("ELF note overflow")?).ok_or_else(||"truncated ELF note".into())
}
fn get<const N:usize>(b:&[u8],i:usize)->Result<[u8;N]> {Ok(range(b,i,N)?.try_into()?)}
pub(crate) fn build_id(file:&[u8])->Result<String> {
    let off=usize::try_from(u64::from_le_bytes(get(file,40)?))?;
    let count=usize::from(u16::from_le_bytes(get(file,60)?));
    if u16::from_le_bytes(get(file,58)?)!=64 || !(1..=4096).contains(&count) {
        return Err("bad ELF build identity section table".into());
    }
    let mut found=None;
    for sh in range(file,off,count*64)?.chunks_exact(64) {
        if u32::from_le_bytes(get(sh,4)?)!=7 {continue;}
        let mut note=range(file,usize::try_from(u64::from_le_bytes(get(sh,24)?))?,
                                usize::try_from(u64::from_le_bytes(get(sh,32)?))?)?;
        while !note.is_empty() {
            let n=u32::from_le_bytes(get(note,0)?) as usize;
            let d=u32::from_le_bytes(get(note,4)?) as usize;
            let ty=u32::from_le_bytes(get(note,8)?);
            note=&note[12..];
            let name=range(note,0,n)?;
            let pos=n.checked_add(3).ok_or("ELF note overflow")?&!3;
            let desc=range(note,pos,d)?;
            if ty==3 && name==b"GNU\0" {
                if !(8..=64).contains(&d) || found.is_some() {return Err("ambiguous ELF build ID".into());}
                found=Some(desc.iter().map(|b|format!("{b:02x}")).collect());
            }
            let d4=d.checked_add(3).ok_or("ELF note overflow")?&!3;
            note=note.get(pos.checked_add(d4).ok_or("ELF note overflow")?..).ok_or("bad ELF note padding")?;
        }
    }
    found.ok_or_else(||"missing GNU build ID".into())
}
fn header(sha:&str,build:&str,size:usize,payload:&[u8])->String {
    format!("{SCHEMA}\t{sha}\t{build}\t{ABI}\t{size}\t{:x}",Sha256::digest(payload))
}
fn valid_name(name:&str)->bool {
    !name.is_empty() && name.len()<=1024 && !name.bytes().any(|b|matches!(b,0|b'\t'|b'\r'|b'\n'))
}
pub(crate) fn generate(image:&mut Image,elf:&[u8],sha:&str,build:&str)->Result<Vec<u8>> {
    image.collect_exports(elf,true)?;
    image.exports.sort_by(|a,b|(&a.name,a.address,a.kind,a.size).cmp(&(&b.name,b.address,b.kind,b.size)));
    let mut data=Vec::new();
    for row in &image.exports {
        if !valid_name(&row.name) {return Err("invalid stock symbol name".into());}
        writeln!(data,"{}\t{:x}\t{}\t{}",row.kind,row.address-image.base,row.size,row.name)?;
    }
    let mut zip=zip::ZipWriter::new(Cursor::new(Vec::new()));
    zip.start_file("stock.tsv",zip::write::SimpleFileOptions::default()
        .last_modified_time(zip::DateTime::default()).compression_method(zip::CompressionMethod::Deflated))?;
    writeln!(zip,"{}",header(sha,build,elf.len(),&data))?;
    zip.write_all(&data)?;
    Ok(zip.finish()?.into_inner())
}
pub(crate) fn load(image:&mut Image,bytes:&[u8],sha:&str,build:&str,size:usize)->Result<()> {
    if bytes.is_empty() {return Err("stock symbol index was not embedded; rebuild with the offline generated index".into());}
    if bytes.len() as u64>LIMIT {return Err("oversized stock index container".into());}
    let mut zip=zip::ZipArchive::new(Cursor::new(bytes))?;
    if zip.len()!=1 {return Err("wrong stock index container".into());}
    let entry=zip.by_name("stock.tsv")?;
    if entry.size()>LIMIT {return Err("stock index payload exceeds limit".into());}
    let mut text=String::new();
    entry.take(LIMIT+1).read_to_string(&mut text)?;
    if text.len() as u64>LIMIT {return Err("stock index payload exceeds limit".into());}
    let (first,payload)=text.split_once('\n').ok_or("missing stock index header")?;
    if first!=header(sha,build,size,payload.as_bytes()) {
        return Err("stock symbol database identity or payload digest mismatch".into());
    }
    let mut exports=Vec::new();
    for line in payload.lines() {
        let mut f=line.splitn(4,'\t');
        let kind=f.next().ok_or("missing type")?.parse::<u8>()?;
        let off=u64::from_str_radix(f.next().ok_or("missing offset")?,16)?;
        let size=f.next().ok_or("missing size")?.parse::<u64>()?;
        let name=f.next().ok_or("missing name")?;
        if !valid_name(name) || !image.valid_index_export(kind,off,size) || exports.len()>=32768 {
            return Err("invalid stock index export".into());
        }
        exports.push(PluginExport{name:name.to_owned(),address:image.base.checked_add(off).ok_or("offset overflow")?,size,kind});
    }
    if exports.is_empty() {return Err("empty stock index".into());}
    image.exports=exports;
    Ok(())
}
