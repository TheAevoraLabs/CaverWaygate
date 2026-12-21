// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

//! Asset Management UI panel for Waygate 0.2.
//!
//! Displays backend-supplied asset registration health and emits explicit user
//! operations. Does not maintain a competing registration database or importer.

use super::diagnostics::format_bytes;
use crate::horizon::white;
use gpui::{prelude::*, *};
use std::path::PathBuf;

/// Overall health status of an asset registration.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AssetHealth {
    Healthy,
    NeedsRepair,
    Missing,
    Stale,
    Unverified,
}

impl AssetHealth {
    pub fn label(self) -> &'static str {
        match self {
            Self::Healthy => "Verified",
            Self::NeedsRepair => "Needs repair",
            Self::Missing => "Missing",
            Self::Stale => "Stale registration",
            Self::Unverified => "Not verified",
        }
    }

    fn colors(self) -> (Rgba, Rgba, Rgba) {
        match self {
            Self::Healthy => (rgb(0x85d1b7), rgba(0x85d1b71f), rgba(0x85d1b755)),
            Self::NeedsRepair | Self::Stale => {
                (rgb(0xf3ce99), rgba(0xf3ce991f), rgba(0xf3ce9955))
            }
            Self::Missing => (rgb(0xf09292), rgba(0xd96b6b24), rgba(0xd96b6b66)),
            Self::Unverified => (rgb(0xa3adc2), rgba(0xffffff10), rgba(0xffffff22)),
        }
    }
}

/// Read-only snapshot of an asset registration supplied to the UI.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AssetRegistrationView {
    pub id: String,
    pub label: String,
    pub path: PathBuf,
    pub health: AssetHealth,
    pub file_count: Option<usize>,
    pub total_bytes: Option<u64>,
    pub detail: String,
}

/// Explicit asset management operations triggered by the UI.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum AssetAction {
    VerifyAssets,
    RepairRegistration,
    ForceReimport,
    ReRegisterExtracted,
    LocateManually,
    RemoveStale(String),
    ReplaceExisting,
    OpenDirectory(PathBuf),
}

/// Backend contract availability flags so the UI never fakes unsupported actions.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AssetBackendCapabilities {
    pub can_verify: bool,
    pub can_repair_registration: bool,
    pub can_force_reimport: bool,
    pub can_reregister_extracted: bool,
    pub can_locate_manually: bool,
    pub can_remove_stale: bool,
    pub can_replace_existing: bool,
}

fn tool_button(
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
        .h(px(34.))
        .px_3()
        .rounded(px(9.))
        .border_1()
        .border_color(white(if enabled { 0.14 } else { 0.06 }))
        .bg(white(if enabled { 0.07 } else { 0.03 }))
        .text_xs()
        .font_weight(FontWeight::MEDIUM)
        .text_color(white(if enabled { 0.92 } else { 0.40 }))
        .when(enabled, |d| {
            d.cursor_pointer()
                .hover(|s| s.bg(white(0.16)).border_color(white(0.28)))
                .on_click(move |_, w, cx| on_click(w, cx))
        })
        .child(label)
}

/// Render the Asset Management section for the Settings / Launcher view.
pub fn render_asset_manager(
    registrations: &[AssetRegistrationView],
    caps: AssetBackendCapabilities,
    confirm_remove_stale: bool,
    on_action: impl Fn(AssetAction, &mut Window, &mut App) + Clone + 'static,
) -> Div {
    let make = |action: AssetAction| {
        let cb = on_action.clone();
        move |w: &mut Window, cx: &mut App| cb(action.clone(), w, cx)
    };

    let mut rows = div().flex().flex_col().gap_2();
    if registrations.is_empty() {
        rows = rows.child(
            div()
                .p_3()
                .rounded(px(10.))
                .border_1()
                .border_color(white(0.08))
                .bg(white(0.03))
                .text_xs()
                .text_color(white(0.65))
                .child("No registered Swordigo asset trees found. Import an APK, bundle, or extracted resources folder."),
        );
    } else {
        for reg in registrations {
            let (fg, bg, border) = reg.health.colors();
            let mut stats = Vec::new();
            if let Some(count) = reg.file_count {
                stats.push(format!("{count} files"));
            }
            if let Some(bytes) = reg.total_bytes {
                stats.push(format_bytes(bytes));
            }
            let stats_line = if stats.is_empty() {
                reg.detail.clone()
            } else {
                format!("{} · {}", stats.join(" · "), reg.detail)
            };

            let open_cb = make(AssetAction::OpenDirectory(reg.path.clone()));
            let is_stale = matches!(reg.health, AssetHealth::Stale | AssetHealth::Missing);
            let remove_id = reg.id.clone();
            let remove_cb = make(AssetAction::RemoveStale(remove_id));

            rows = rows.child(
                div()
                    .flex()
                    .items_center()
                    .gap_3()
                    .p_3()
                    .rounded(px(10.))
                    .border_1()
                    .border_color(white(0.08))
                    .bg(white(0.04))
                    .child(
                        div()
                            .flex_1()
                            .min_w_0()
                            .flex()
                            .flex_col()
                            .gap_1()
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
                                            .child(reg.health.label()),
                                    )
                                    .child(
                                        div()
                                            .text_sm()
                                            .font_weight(FontWeight::SEMIBOLD)
                                            .truncate()
                                            .child(reg.label.clone()),
                                    ),
                            )
                            .child(
                                div()
                                    .text_xs()
                                    .text_color(white(0.62))
                                    .truncate()
                                    .child(reg.path.display().to_string()),
                            )
                            .when(!stats_line.is_empty(), |d| {
                                d.child(
                                    div()
                                        .text_xs()
                                        .text_color(white(0.70))
                                        .child(stats_line),
                                )
                            }),
                    )
                    .child(tool_button(
                        format!("asset-open-{}", reg.id),
                        "Open folder",
                        !reg.path.as_os_str().is_empty(),
                        open_cb,
                    ))
                    .when(is_stale, |d| {
                        d.child(tool_button(
                            format!("asset-rm-{}", reg.id),
                            if confirm_remove_stale {
                                "Confirm forget"
                            } else {
                                "Remove stale"
                            },
                            caps.can_remove_stale,
                            remove_cb,
                        ))
                    }),
            );
        }
    }

    let actions = div()
        .flex()
        .flex_wrap()
        .gap_2()
        .child(tool_button(
            "asset-verify",
            "Verify assets",
            caps.can_verify,
            make(AssetAction::VerifyAssets),
        ))
        .child(tool_button(
            "asset-repair-reg",
            "Repair registration",
            caps.can_repair_registration,
            make(AssetAction::RepairRegistration),
        ))
        .child(tool_button(
            "asset-force-reimport",
            "Force reimport",
            caps.can_force_reimport,
            make(AssetAction::ForceReimport),
        ))
        .child(tool_button(
            "asset-reregister",
            "Re-register extracted",
            caps.can_reregister_extracted,
            make(AssetAction::ReRegisterExtracted),
        ))
        .child(tool_button(
            "asset-locate",
            "Locate manually",
            caps.can_locate_manually,
            make(AssetAction::LocateManually),
        ))
        .child(tool_button(
            "asset-replace",
            "Replace existing assets",
            caps.can_replace_existing,
            make(AssetAction::ReplaceExisting),
        ));

    div()
        .flex()
        .flex_col()
        .gap_3()
        .pt_5()
        .pb_2()
        .child(
            div()
                .flex()
                .flex_col()
                .gap_1()
                .child(
                    div()
                        .text_lg()
                        .font_weight(FontWeight::SEMIBOLD)
                        .child("Asset management"),
                )
                .child(
                    div()
                        .text_sm()
                        .text_color(white(0.67))
                        .child("Inspect shared Swordigo resources, fix broken registrations, or replace an existing import."),
                ),
        )
        .child(rows)
        .child(actions)
}

/// Pure snapshot-based builder for the UI thread (zero filesystem I/O).
pub fn describe_assets_from_health(
    path: &std::path::Path,
    health: Option<&crate::installation_health::InstallationHealth>,
    verified_detail: Option<&str>,
) -> Vec<AssetRegistrationView> {
    use crate::installation_health::HealthState;
    if path.as_os_str().is_empty() {
        return Vec::new();
    }
    let (state, detail) = match health {
        Some(h) if matches!(h.assets.state, HealthState::Missing | HealthState::NotFile | HealthState::Unreadable) => (
            AssetHealth::Missing,
            "Directory is missing or unreadable on disk. Removing stale registration forgets the link only and deletes no files.".into(),
        ),
        Some(_) if verified_detail.is_some() => (
            AssetHealth::Healthy,
            verified_detail.unwrap_or_default().to_owned(),
        ),
        Some(h) if h.startup_scene.state == HealthState::Present => (
            AssetHealth::Unverified,
            "Startup scene present. Use Verify assets to check integrity.".into(),
        ),
        Some(h) if matches!(h.startup_scene.state, HealthState::Missing | HealthState::NotFile | HealthState::Unreadable) => (
            AssetHealth::NeedsRepair,
            "Directory exists but startup scene (menu.scene) is missing or unreadable.".into(),
        ),
        _ => (
            AssetHealth::Unverified,
            "Health check pending. Use Refresh or Verify assets.".into(),
        ),
    };
    vec![AssetRegistrationView {
        id: "active-assets".into(),
        label: "Shared Swordigo resources".into(),
        path: path.to_path_buf(),
        health: state,
        file_count: None,
        total_bytes: None,
        detail,
    }]
}

/// Build an honest read-only [`AssetRegistrationView`] from the currently configured path.
///
/// Never claims verified from file existence alone: `verified_detail` must come from a real
/// `Library::verify_assets()` run on the current path.
pub fn describe_current_assets(
    path: &std::path::Path,
    verified_detail: Option<&str>,
) -> Vec<AssetRegistrationView> {
    if path.as_os_str().is_empty() {
        return Vec::new();
    }
    let exists = path.is_dir();
    let has_menu = exists && path.join("menu.scene").is_file();
    let (health, detail) = if !exists {
        (
            AssetHealth::Missing,
            "Directory no longer exists on disk. Removing stale registration forgets the link only and deletes no files.".into(),
        )
    } else if let Some(msg) = verified_detail {
        (AssetHealth::Healthy, msg.to_owned())
    } else if has_menu {
        (
            AssetHealth::Unverified,
            "Startup scene present. Use Verify assets to check integrity.".into(),
        )
    } else {
        (
            AssetHealth::NeedsRepair,
            "Directory exists but menu.scene was not found.".into(),
        )
    };
    vec![AssetRegistrationView {
        id: "active-assets".into(),
        label: "Shared Swordigo resources".into(),
        path: path.to_path_buf(),
        health,
        file_count: None,
        total_bytes: None,
        detail,
    }]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[::core::prelude::rust_2024::test]
    fn empty_assets_path_returns_no_rows() {
        assert!(describe_current_assets(std::path::Path::new(""), None).is_empty());
    }

    #[::core::prelude::rust_2024::test]
    fn missing_assets_path_reports_missing_health() {
        let rows = describe_current_assets(std::path::Path::new("/nonexistent/waygate-assets-xyz"), None);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].health, AssetHealth::Missing);
    }

    #[::core::prelude::rust_2024::test]
    fn existing_assets_stay_unverified_until_backend_verifies() {
        let dir = std::env::temp_dir().join(format!("waygate-asset-honesty-{}", std::process::id()));
        let _ = std::fs::create_dir_all(&dir);
        let _ = std::fs::write(dir.join("menu.scene"), b"scene");
        let unverified = describe_current_assets(&dir, None);
        assert_eq!(unverified[0].health, AssetHealth::Unverified);
        let verified = describe_current_assets(&dir, Some("Verified 1 files"));
        assert_eq!(verified[0].health, AssetHealth::Healthy);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
