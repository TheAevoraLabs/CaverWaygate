// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

mod assets;
mod desktop;
mod engine_settings;
mod engines;
mod horizon;
mod library;
mod scenery;
mod store;
mod ui;
mod update;
use library::*;
fn main() -> Result<()> {
    if std::env::args_os()
        .nth(1)
        .is_some_and(|s| s == "--version-json")
    {
        println!(
            "{}",
            serde_json::json!({
                "product":"waygate","version":env!("CARGO_PKG_VERSION"),
                "build":env!("WAYGATE_BUILD").parse::<u64>()?,
                "absolute":env!("WAYGATE_ABSOLUTE").parse::<u64>()?,
                "distribution":env!("WAYGATE_DISTRIBUTION"),"target":env!("WAYGATE_TARGET")
            })
        );
        return Ok(());
    }
    let mut lib = Library::open()?;
    let mut args = std::env::args_os().skip(1);
    match args.next().and_then(|s| s.into_string().ok()).as_deref() {
        Some("--replace-waygate") => update::replace(
            &lib.root,
            &std::path::PathBuf::from(args.next().ok_or("Missing launcher")?),
        )?,
        Some("update-engine") => println!("{}", lib.update(false, &|_, _| {})?),
        Some("manage-engine") => println!(
            "{}",
            lib.manage_local(&std::path::PathBuf::from(
                args.next().ok_or("Expected trusted executable path")?
            ))?
        ),
        Some("register-engine") => lib.register(&std::path::PathBuf::from(
            args.next().ok_or("Expected trusted executable path")?,
        ))?,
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
        _ => {
            let _session = update::session(&lib.root)?;
            ui::run(lib)
        }
    }
    Ok(())
}
