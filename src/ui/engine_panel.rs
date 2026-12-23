// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

//! Engine management summary and health presentation helpers for Waygate 0.2.
//!
//! Displays installed engine version, architecture, SHA-256 prefix, and health
//! badge, with actions to open the installed directory, verify, or repair/reinstall.

use crate::horizon::white;
use gpui::{prelude::*, *};
use std::path::{Path, PathBuf};

/// Health classification for an installed runtime executable.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EngineHealth {
    Ready,
    Missing,
    VerificationRequired,
    Broken,
}

impl EngineHealth {
    pub fn label(self) -> &'static str {
        match self {
            Self::Ready => "Installed",
            Self::Missing => "Not found",
            Self::VerificationRequired => "Not checked",
            Self::Broken => "Needs repair",
        }
    }

    fn colors(self) -> (Rgba, Rgba, Rgba) {
        match self {
            Self::Ready => (rgb(0x85d1b7), rgba(0x85d1b71f), rgba(0x85d1b755)),
            Self::VerificationRequired => (rgb(0xf3ce99), rgba(0xf3ce991f), rgba(0xf3ce9955)),
            Self::Missing | Self::Broken => (rgb(0xf09292), rgba(0xd96b6b24), rgba(0xd96b6b66)),
        }
    }
}

/// Read-only summary of a configured engine runtime.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EngineHealthInfo {
    pub edition: String,
    pub path: PathBuf,
    pub version: Option<String>,
    pub architecture: String,
    pub sha256_prefix: Option<String>,
    pub managed: bool,
    pub health: EngineHealth,
    pub detail: String,
}

/// Explicit actions emitted by the engine health panel.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum EnginePanelAction {
    OpenDirectory(PathBuf),
    VerifyInstallation,
    RepairOrReinstall,
}

fn btn(
    id: impl Into<SharedString>,
    label: &'static str,
    enabled: bool,
    on_click: impl Fn(&mut Window, &mut App) + 'static,
) -> Stateful<Div> {
    div()
        .id(id.into())
        .flex()
        .flex_none()
        .items_center()
        .justify_center()
        .h(px(32.))
        .px_3()
        .rounded(px(8.))
        .border_1()
        .border_color(white(if enabled { 0.14 } else { 0.06 }))
        .bg(white(if enabled { 0.07 } else { 0.03 }))
        .text_xs()
        .font_weight(FontWeight::MEDIUM)
        .text_color(white(if enabled { 0.92 } else { 0.42 }))
        .when(enabled, |d| {
            d.cursor_pointer()
                .hover(|s| s.bg(white(0.16)).border_color(white(0.28)))
                .on_click(move |_, w, cx| on_click(w, cx))
        })
        .child(label)
}

/// Pure snapshot-based builder for the UI thread (zero filesystem I/O).
pub fn inspect_engine_from_health(
    edition: &str,
    path: &Path,
    managed: bool,
    version: Option<String>,
    sha256: Option<&str>,
    platform: &str,
    verified: bool,
    health_state: Option<crate::installation_health::HealthState>,
) -> EngineHealthInfo {
    use crate::installation_health::HealthState;
    let (health, detail) = if path.as_os_str().is_empty() {
        (
            EngineHealth::Missing,
            "No engine executable configured for this profile.".into(),
        )
    } else {
        match health_state {
            Some(HealthState::Missing | HealthState::NotFile | HealthState::Unreadable) => (
                EngineHealth::Missing,
                "Executable not found or unreadable at the configured path.".into(),
            ),
            Some(HealthState::Changed) => (
                if managed { EngineHealth::Broken } else { EngineHealth::VerificationRequired },
                "Executable or companion changed since registration. Manual launch can be approved.".into(),
            ),
            Some(HealthState::Present) if verified => (
                EngineHealth::Ready,
                "Compatible and trusted to launch. Official signatures and manual approval are distinct.".into(),
            ),
            Some(HealthState::Unverified) | Some(HealthState::Present) => (
                EngineHealth::VerificationRequired,
                if managed {
                    "Managed runtime present. Run Verify installation to confirm capabilities.".into()
                } else {
                    "Manual runtime selected. Detection is optional; Play remains available.".into()
                },
            ),
            _ => (
                EngineHealth::VerificationRequired,
                "Health check pending. Run Refresh or Verify installation.".into(),
            ),
        }
    };
    EngineHealthInfo {
        edition: edition.to_owned(),
        path: path.to_path_buf(),
        version,
        architecture: platform.to_owned(),
        sha256_prefix: sha256.map(|s| s.chars().take(12).collect()),
        managed,
        health,
        detail,
    }
}

/// Inspect a local engine path conservatively (never claims verified from existence alone).
pub fn inspect_engine_basic(
    edition: &str,
    path: &Path,
    managed: bool,
    version: Option<String>,
    sha256: Option<&str>,
    platform: &str,
    verified: bool,
) -> EngineHealthInfo {
    let exists = !path.as_os_str().is_empty() && path.is_file();
    let (health, detail) = if !exists {
        (
            EngineHealth::Missing,
            "Executable not found at the configured path.".into(),
        )
    } else if verified {
        (
            EngineHealth::Ready,
            "Capabilities probe passed for this executable.".into(),
        )
    } else if managed {
        (
            EngineHealth::VerificationRequired,
            "Managed runtime file is present. Run Verify installation to confirm capabilities.".into(),
        )
    } else {
        (
            EngineHealth::VerificationRequired,
            "External runtime present. Verify capabilities before launching; Waygate does not repair external executables.".into(),
        )
    };
    EngineHealthInfo {
        edition: edition.to_owned(),
        path: path.to_path_buf(),
        version,
        architecture: platform.to_owned(),
        sha256_prefix: sha256.map(|s| s.chars().take(12).collect()),
        managed,
        health,
        detail,
    }
}

/// Render the compact engine health summary card.
pub fn render_engine_health_card(
    info: &EngineHealthInfo,
    can_verify: bool,
    can_repair: bool,
    on_action: impl Fn(EnginePanelAction, &mut Window, &mut App) + Clone + 'static,
) -> Div {
    let (fg, bg, border) = info.health.colors();
    let open_dir = info
        .path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .map(Path::to_path_buf)
        .unwrap_or_else(|| info.path.clone());
    let has_dir = !open_dir.as_os_str().is_empty();

    let cb_open = on_action.clone();
    let cb_verify = on_action.clone();
    let cb_repair = on_action;

    let mut meta = vec![info.architecture.clone()];
    if let Some(ver) = &info.version {
        meta.push(format!("v{ver}"));
    }
    if let Some(hash) = &info.sha256_prefix {
        meta.push(format!("sha256:{hash}"));
    }
    meta.push(if info.managed { "Managed" } else { "External" }.into());

    div()
        .flex()
        .flex_col()
        .gap_2()
        .p_3()
        .rounded(px(10.))
        .border_1()
        .border_color(white(0.10))
        .bg(white(0.04))
        .child(
            div()
                .flex()
                .items_center()
                .gap_2()
                .child(
                    div()
                        .px_2()
                        .py(px(2.))
                        .rounded(px(6.))
                        .border_1()
                        .border_color(border)
                        .bg(bg)
                        .text_xs()
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(fg)
                        .child(info.health.label()),
                )
                .child(
                    div()
                        .text_sm()
                        .font_weight(FontWeight::SEMIBOLD)
                        .child(info.edition.clone()),
                )
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .text_xs()
                        .text_color(white(0.62))
                        .truncate()
                        .child(meta.join(" · ")),
                ),
        )
        .child(
            div()
                .text_xs()
                .text_color(white(0.65))
                .truncate()
                .child(info.path.display().to_string()),
        )
        .child(
            div()
                .text_xs()
                .text_color(white(0.72))
                .child(info.detail.clone()),
        )
        .child(
            div()
                .flex()
                .flex_wrap()
                .gap_2()
                .child(btn(
                    "engine-open-dir",
                    "Open engine directory",
                    has_dir,
                    move |w, cx| cb_open(EnginePanelAction::OpenDirectory(open_dir.clone()), w, cx),
                ))
                .child(btn(
                    "engine-verify",
                    "Verify installation",
                    can_verify,
                    move |w, cx| cb_verify(EnginePanelAction::VerifyInstallation, w, cx),
                ))
                .when(info.managed, |d| {
                    d.child(btn(
                        "engine-repair",
                        if info.health == EngineHealth::Missing {
                            "Install engine"
                        } else {
                            "Repair / reinstall"
                        },
                        can_repair,
                        move |w, cx| cb_repair(EnginePanelAction::RepairOrReinstall, w, cx),
                    ))
                }),
        )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[::core::prelude::rust_2024::test]
    fn missing_engine_reports_missing_health() {
        let info = inspect_engine_basic(
            "ReCaver Nightly",
            Path::new("/nonexistent/ReCaver-nightly"),
            true,
            None,
            None,
            "x86_64-unknown-linux-gnu",
            false,
        );
        assert_eq!(info.health, EngineHealth::Missing);
        assert_eq!(info.edition, "ReCaver Nightly");
    }

    #[::core::prelude::rust_2024::test]
    fn existing_engine_requires_verification_before_ready() {
        let path = std::env::temp_dir().join(format!("waygate-eng-honesty-{}", std::process::id()));
        let _ = std::fs::write(&path, b"bin");
        let unverified = inspect_engine_basic("ReCaver Nightly", &path, true, None, None, "x86_64", false);
        assert_eq!(unverified.health, EngineHealth::VerificationRequired);
        let verified = inspect_engine_basic("ReCaver Nightly", &path, true, None, None, "x86_64", true);
        assert_eq!(verified.health, EngineHealth::Ready);
        let _ = std::fs::remove_file(&path);
    }
}
