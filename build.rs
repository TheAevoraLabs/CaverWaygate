// SPDX-License-Identifier: GPL-3.0-only

fn main() {
    println!("cargo:rerun-if-changed=assets/waygate-icon.ico");
    println!("cargo:rerun-if-changed=assets/waygate.rc");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        embed_resource::compile_for("assets/waygate.rc", ["waygate"], embed_resource::NONE)
            .manifest_required()
            .expect("embed the Waygate application icon");
    }
}
