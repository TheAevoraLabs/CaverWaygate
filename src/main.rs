// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

mod desktop;
mod engine_settings;
mod horizon;
mod library;
mod scenery;
mod store;
mod ui;
use library::*;
fn main() -> Result<()> {
    let mut lib = Library::open()?;
    let mut args = std::env::args_os().skip(1);
    match args.next().and_then(|s| s.into_string().ok()).as_deref() {
        Some("import") => {
            for p in args {
                lib.import(std::path::Path::new(&p))?;
            }
        }
        Some("smoke") => {
            for i in 0..lib.profiles.len() {
                lib.selected = i;
                println!("{} {}", lib.profile().title, lib.dir().display());
                lib.launch(
                    true,
                    |event| {
                        if let LaunchStatus::Message(text) = event {
                            println!("{text}");
                        }
                    },
                    std::sync::mpsc::channel().1,
                )?;
            }
        }
        _ => ui::run(lib),
    }
    Ok(())
}
