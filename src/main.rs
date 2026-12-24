// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod archive_helpers;
mod session_pipe;
mod zip_guard;
mod startup;
mod installation_health;
mod assets;
mod desktop;
mod engine_settings;
mod security_policy;
mod engines;
mod engine_trust;
mod horizon;
mod library;
mod legacy_display;
mod scenery;
mod store;
mod swordfare;
mod swordfare_runner;
mod ui;
mod update;
use library::*;
fn main() -> Result<()> {
    let result = run();
    #[cfg(windows)]
    if let Err(error) = &result {
        use std::io::Write;
        if let Some(dirs) = directories::ProjectDirs::from("org", "Aevora", "CaverWaygate") {
            let root = dirs.data_local_dir();
            let _ = std::fs::create_dir_all(root);
            if let Ok(mut log) = std::fs::OpenOptions::new().create(true).append(true).open(root.join("startup.log")) {
                let _ = writeln!(log, "{} {error}", stamp());
            }
        }
    }
    result
}
fn run() -> Result<()> {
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
                "distribution":env!("WAYGATE_DISTRIBUTION"),"target":env!("WAYGATE_TARGET"),
                "legacySwordfare":swordfare::available(),
                "swordfareRunnerSha256":swordfare_runner::bundled_digest()
            })
        );
        return Ok(());
    }
    let mut worker_args = std::env::args_os().skip(1);
    if worker_args.next().as_deref() == Some(std::ffi::OsStr::new(swordfare::WORKER_SWITCH)) {
        #[cfg(feature = "legacy-swordfare")]
        return swordfare_preflight::run_worker(worker_args)
            .map_err(|err| format!("Swordfare preflight: {err}").into());
        #[cfg(not(feature = "legacy-swordfare"))]
        return Err(swordfare::unavailable_message().into());
    }
    let mut swordfare_args = std::env::args_os().skip(1);
    if let Some(switch) = swordfare_args.next()
        && let Some(switch @ ("--swordfare" | "--swordfare-smoke" | "--swordfare-experimental" | "--swordfare-experimental-smoke")) = switch.to_str()
    {
        return swordfare::launch(switch, swordfare_args);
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
        Some("register-engine") => {
            let path=std::path::PathBuf::from(args.next().ok_or("Expected executable path")?);
            let trust=match args.next().as_deref().and_then(|s|s.to_str()) {
                None=>false,
                Some("--trust-exact") if args.next().is_none()=>true,
                _=>return Err("Expected: register-engine PATH [--trust-exact]".into())
            };
            lib.register(&path)?;
            if trust {
                let light=lib.profile().light;
                let (identity,_)=lib.launch_engine_identity(light)?;
                lib.remember_selected_engine(light,&identity)?;
            }
        },
        Some("trust-engine") => {
            if args.next().as_deref()!=Some(std::ffi::OsStr::new("--trust-exact")) || args.next().is_some() {
                return Err("Expected: trust-engine --trust-exact (selected engine; explicitly approves current executable and companions)".into());
            }
            let light=lib.profile().light;
            let (identity,_)=lib.launch_engine_identity(light)?;
            lib.remember_selected_engine(light,&identity)?;
            println!("Exact engine copy manually trusted; this is not an official signature.");
        },
        Some("smoke-swordfare-profile") => {
            let trust = match args.next().as_deref().and_then(|s| s.to_str()) {
                None => false,
                Some("--trust-installed-mods") if args.next().is_none() => true,
                _ => return Err("Expected: smoke-swordfare-profile [--trust-installed-mods]".into()),
            };
            if lib.legacy_engine().is_none() {
                return Err("No Legacy engine registered".into());
            }
            lib.profiles[lib.selected].choose_engine(library::EngineProfile::Legacy);
            let (tx, rx) = std::sync::mpsc::channel();
            if trust { tx.send(library::SessionCommand::LegacySmokeTrustInstalledMods)?; }
            lib.launch(true, |msg| {
                if let LaunchStatus::Message(text) = msg { println!("{text}"); }
            }, rx)?;
        }
        Some("register-legacy") => {
            let package = std::path::PathBuf::from(args.next().ok_or("Expected a stock ARM64 engine library")?);
            if args.next().is_some() { return Err("Expected: register-legacy STOCK_ENGINE.so".into()); }
            lib.import_legacy_stock(&package)?;
        }
        Some("register-swordfare") => {
            let package = std::path::PathBuf::from(args.next().ok_or("Expected original APK path")?);
            let assets = std::path::PathBuf::from(args.next().ok_or("Expected staged assets root")?);
            if args.next().is_some() { return Err("Expected: register-swordfare PACKAGE ASSETS_ROOT".into()); }
            lib.register_swordfare(swordfare::validated_profile(package, assets)?)?;
        }
        Some("archive-profile") => {
            let index = args.next().and_then(|value| value.into_string().ok())
                .ok_or("Expected: archive-profile INDEX (zero-based)")?.parse::<usize>()?;
            if args.next().is_some() { return Err("Expected: archive-profile INDEX (zero-based)".into()); }
            println!("{}", lib.archive_profile(index)?.display());
        }
        Some("installation-health") => println!("{}", serde_json::to_string(&lib.installation_health())?),
        Some("verify-engine") => {
            let (light, preflight, structured, version, integrity_warning) = lib.inspect_selected_engine(lib.profile().light)?;
            println!("{}", serde_json::json!({"light":light,"version":version,"nativePreflight":preflight,
                "structuredStartup":structured,"integrityWarning":integrity_warning,
                "trust":lib.selected_engine_trust_label(lib.profile().light)?}));
        }
        Some("verify-assets") => println!("{}", lib.verify_assets()?),
        Some("register-assets") => {
            lib.register_assets(std::path::Path::new(&args.next().ok_or("Expected resources directory")?))?;
            println!("{}", assets::import_summary(&lib.assets));
        }
        Some("remove-stale-assets") => lib.remove_stale_assets()?,
        Some("import") => {
            for p in args {
                println!("{}", lib.import_progress(std::path::Path::new(&p), &|_| {})?);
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
