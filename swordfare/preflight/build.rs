// SPDX-License-Identifier: GPL-3.0-only
fn main() {
    const INDEX:&str="generated/swordfare-stock-arm64-v1.idx";
    println!("cargo:rerun-if-changed={INDEX}");
    let bytes=match std::fs::read(INDEX) {
        Ok(data)=>data,
        Err(err) if err.kind()==std::io::ErrorKind::NotFound=>Vec::new(),
        Err(err)=>panic!("cannot read stock index: {err}"),
    };
    let out=std::path::PathBuf::from(std::env::var_os("OUT_DIR").expect("OUT_DIR"));
    std::fs::write(out.join("stock.idx"),bytes).expect("stage stock symbol index");
}
