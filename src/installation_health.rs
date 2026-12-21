// SPDX-License-Identifier: GPL-3.0-only
//! Read-only reconciliation for a selected library snapshot. Never runs an executable.
#![allow(dead_code)] // The versioned health interface is consumed by the GPUI workstream.

use crate::library::{EngineProfile, Library, Result};
use serde::Serialize;
use std::{fs, io, path::{Path, PathBuf}, time::{SystemTime, UNIX_EPOCH}};

#[derive(Debug, Clone, Copy)]
pub(crate) enum FolderKind { Assets, Engine, Legacy, Instance, Saves, Mods, Diagnostics }

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum HealthState {
    Unconfigured, Missing, NotFile, Unreadable, Unverified, Present, Changed,
    StaleRegistration, Busy, Unsupported,
}

#[derive(Debug, Clone, Serialize)]
pub(crate) struct HealthEntry {
    pub path: PathBuf,
    pub state: HealthState,
    pub size: Option<u64>,
    pub modified_ns: Option<u128>,
}

fn entry(path: &Path, directory: bool) -> HealthEntry {
    let mut info = HealthEntry {
        path: path.to_owned(), state: HealthState::Unconfigured, size: None, modified_ns: None,
    };
    if path.as_os_str().is_empty() {
        return info;
    }
    info.state = match fs::metadata(path) {
        Ok(m) if (directory && m.is_dir()) || (!directory && m.is_file()) => {
            info.size = if directory { None } else { Some(m.len()) };
            info.modified_ns = m.modified().ok().and_then(|t: SystemTime| {
                t.duration_since(UNIX_EPOCH).ok().map(|d| d.as_nanos())
            });
            HealthState::Present
        }
        Ok(_) => HealthState::NotFile,
        Err(e) if e.kind() == io::ErrorKind::NotFound => HealthState::Missing,
        Err(_) => HealthState::Unreadable,
    };
    info
}

#[derive(Debug, Clone, Serialize)]
pub(crate) struct InstallationHealth {
    pub assets: HealthEntry,
    pub startup_scene: HealthEntry,
    pub integrity_manifest: HealthEntry,
    pub engine: HealthEntry,
    pub companion: HealthEntry,
    pub legacy: HealthEntry,
    pub registration: HealthState,
    pub selected: usize,
}

impl Library {
    pub(crate) fn installation_folder(&self, kind: FolderKind) -> PathBuf {
        match kind {
            FolderKind::Assets if self.assets.as_os_str().is_empty() => self.root.join("assets"),
            FolderKind::Assets => self.assets.clone(),
            FolderKind::Engine => self.engine(self.profile().light).parent()
                .filter(|p| !p.as_os_str().is_empty()).map_or_else(|| self.root.join("engines"), Path::to_owned),
            FolderKind::Legacy => self.root.join("legacy-engine"),
            FolderKind::Instance | FolderKind::Diagnostics => self.dir(),
            FolderKind::Saves => self.dir().join("saves"),
            FolderKind::Mods => self.dir().join("mods"),
        }
    }

    pub(crate) fn initialize_installation_folders(&self) -> Result<()> {
        for dir in ["assets", "engines", "legacy-engine"] {
            fs::create_dir_all(self.root.join(dir))?;
        }
        for i in 0..self.profiles.len() {
            let profile = self.profile_dir(i);
            for dir in ["data", "saves", "cache", "mods"] {
                fs::create_dir_all(profile.join(dir))?;
            }
        }
        Ok(())
    }

    pub(crate) fn installation_health(&self) -> InstallationHealth {
        let assets = entry(&self.assets, true);
        let mut startup_scene = entry(&self.assets.join("menu.scene"), false);
        if self.assets.as_os_str().is_empty() {
            startup_scene = entry(Path::new(""), false);
        } else if startup_scene.state == HealthState::Present && startup_scene.size == Some(0) {
            startup_scene.state = HealthState::Unreadable;
        }
        let integrity_manifest = entry(&self.assets.parent()
            .filter(|p| !p.as_os_str().is_empty())
            .map_or_else(PathBuf::new, |p| p.join("waygate-integrity-v1.json")), false);
        let light = self.profile().engine_profile() == EngineProfile::Light;
        let path = self.engine(light);
        let mut engine = entry(path, false);
        if engine.state == HealthState::Present && self.expected_engine_hash(light).is_none() {
            engine.state = HealthState::Unverified;
        }
        let mut companion = entry(Path::new(""), false);
        if cfg!(windows) && !path.as_os_str().is_empty() {
            companion = entry(&path.with_file_name("SDL3.dll"), false);
        } else if !cfg!(windows) { companion.state = HealthState::Unsupported; }
        let mut legacy = entry(&self.legacy_engine().unwrap_or_else(|| self.legacy_engine_path()), false);
        if !crate::swordfare::available() { legacy.state = HealthState::Unsupported; }
        let registration = match self.registration_current() {
            Ok(true) => HealthState::Present,
            Ok(false) => HealthState::StaleRegistration,
            Err(_) => HealthState::Unreadable,
        };
        InstallationHealth { assets, startup_scene, integrity_manifest, engine, companion, legacy,
                             registration, selected: self.selected }
    }
}
