// SPDX-License-Identifier: GPL-3.0-only
//! Responsive live installation health and Open Folder UI panel (WG02-34).
//!
//! Consumes `crate::installation_health::InstallationHealth` snapshots produced on a
//! background worker and enforces single-flight, revision-keyed reconciliation.
//! Never runs an executable, never mutates missing registrations, and never treats
//! `Present` as proof of integrity.

use crate::horizon::white;
use crate::installation_health::{FolderKind, HealthEntry, HealthState, InstallationHealth};
use gpui::{prelude::*, *};
use std::path::{Path, PathBuf};

/// Single-flight, revision-keyed state for background health reconciliation.
#[derive(Debug, Default)]
pub struct HealthMonitorState {
    pub snapshot: Option<InstallationHealth>,
    pub snapshot_selected: Option<usize>,
    pub snapshot_revision: u64,
    pub revision: u64,
    pub in_flight: bool,
    pub queued: bool,
    pub last_checked_secs: Option<u64>,
}

impl HealthMonitorState {
    /// Bump the revision when the active selection or library state changes.
    pub fn bump_revision(&mut self) -> u64 {
        self.revision = self.revision.wrapping_add(1);
        self.revision
    }

    /// Begin a health check if none is currently running; otherwise queue one follow-up.
    pub fn try_begin(&mut self) -> Option<u64> {
        if self.in_flight {
            self.queued = true;
            return None;
        }
        self.in_flight = true;
        self.queued = false;
        Some(self.revision)
    }

    /// Apply a completed snapshot only if it still matches the current selection and revision.
    /// Returns `(accepted, should_run_queued)`.
    pub fn finish(
        &mut self,
        selected: usize,
        request_rev: u64,
        current_selected: usize,
        health: InstallationHealth,
    ) -> (bool, bool) {
        self.in_flight = false;
        let run_queued = std::mem::take(&mut self.queued);
        let matches = selected == current_selected && request_rev == self.revision;
        if matches {
            self.snapshot_selected = Some(selected);
            self.snapshot_revision = request_rev;
            self.snapshot = Some(health);
        }
        (matches, run_queued)
    }

    /// Return the active snapshot only if it matches both `current_selected` and current `revision`.
    pub fn current_for(&self, current_selected: usize) -> Option<&InstallationHealth> {
        if self.snapshot_selected == Some(current_selected)
            && self.snapshot_revision == self.revision
        {
            self.snapshot.as_ref()
        } else {
            None
        }
    }

    pub fn has_stale_registration(&self, current_selected: usize) -> bool {
        self.current_for(current_selected)
            .is_some_and(|h| h.registration == HealthState::StaleRegistration)
    }
}

/// Actions emitted by the installation health panel.
#[derive(Clone, Debug)]
pub enum HealthPanelAction {
    Refresh,
    ReloadLibrary,
    VerifyAssets,
    VerifyEngine,
    LocateAssets,
    RepairEngine,
    ReimportAssets,
    OpenFolder(FolderKind),
}

/// Find the nearest existing parent directory for safe Open Folder recovery.
/// Preserves the caller's original path string unchanged.
pub fn nearest_existing_parent(path: &Path) -> Option<PathBuf> {
    if path.as_os_str().is_empty() {
        return None;
    }
    let mut cur = Some(path);
    while let Some(p) = cur {
        if p.is_dir() {
            return Some(p.to_path_buf());
        }
        cur = p.parent().filter(|parent| !parent.as_os_str().is_empty());
    }
    None
}

pub fn state_badge(state: HealthState) -> (&'static str, Rgba, Rgba, Rgba) {
    match state {
        HealthState::Present => ("PRESENT", rgb(0x85d1b7), rgba(0x85d1b71f), rgba(0x85d1b755)),
        HealthState::Unverified => ("UNVERIFIED", rgb(0xf3ce99), rgba(0xf3ce991f), rgba(0xf3ce9955)),
        HealthState::Changed | HealthState::StaleRegistration => {
            ("CHANGED", rgb(0xf3ce99), rgba(0xf3ce9926), rgba(0xf3ce9966))
        }
        HealthState::Missing | HealthState::NotFile | HealthState::Unreadable => {
            ("MISSING", rgb(0xf09292), rgba(0xd96b6b24), rgba(0xd96b6b66))
        }
        HealthState::Busy => ("BUSY", rgb(0x88b8f2), rgba(0x88b8f21f), rgba(0x88b8f255)),
        HealthState::Unconfigured => ("NOT SET", rgb(0xa3adc2), rgba(0xffffff10), rgba(0xffffff22)),
        HealthState::Unsupported => ("N/A", rgb(0x8f98ad), rgba(0xffffff0c), rgba(0xffffff1a)),
    }
}

fn state_hint(state: HealthState) -> &'static str {
    match state {
        HealthState::Present => "Metadata check passed (run Verify for integrity).",
        HealthState::Unverified => "No verified trust record stored; re-register or verify explicitly.",
        HealthState::Changed => "File changed since registration; verify or re-register.",
        HealthState::StaleRegistration => "Library metadata changed in another session. Click Refresh.",
        HealthState::Missing => "Path not found on disk (registration preserved).",
        HealthState::NotFile => "Unexpected entry type at configured path.",
        HealthState::Unreadable => "Path could not be read or is empty.",
        HealthState::Busy => "An operation is currently active.",
        HealthState::Unconfigured => "Not configured yet.",
        HealthState::Unsupported => "Not applicable on this platform.",
    }
}

fn pill_btn(
    id: impl Into<SharedString>,
    label: &'static str,
    enabled: bool,
    accent: bool,
    on_click: impl Fn(&mut Window, &mut App) + 'static,
) -> Stateful<Div> {
    let (bg, border, fg): (Hsla, Hsla, Hsla) = if accent && enabled {
        (rgba(0xf3cb91dd).into(), rgba(0xf3cf95ff).into(), rgb(0x251627).into())
    } else {
        (
            white(if enabled { 0.07 } else { 0.03 }),
            white(if enabled { 0.14 } else { 0.06 }),
            white(if enabled { 0.92 } else { 0.40 }),
        )
    };
    div()
        .id(id.into())
        .flex()
        .flex_none()
        .items_center()
        .justify_center()
        .h(px(30.))
        .px_3()
        .rounded(px(8.))
        .border_1()
        .border_color(border)
        .bg(bg)
        .text_xs()
        .font_weight(FontWeight::MEDIUM)
        .text_color(fg)
        .when(enabled, |d| {
            d.cursor_pointer()
                .hover(|s| s.opacity(0.9))
                .on_click(move |_, w, cx| on_click(w, cx))
        })
        .child(label)
}

fn health_row(label: &'static str, entry: &HealthEntry, optional_missing: bool) -> Div {
    let (badge, fg, bg, border, hint) = if optional_missing && entry.state == HealthState::Missing {
        (
            "OPTIONAL",
            rgb(0xa3adc2),
            rgba(0xffffff10),
            rgba(0xffffff22),
            "No managed integrity manifest (normal for manually registered folders).",
        )
    } else {
        let (b, f, bg, br) = state_badge(entry.state);
        (b, f, bg, br, state_hint(entry.state))
    };
    let path_str = if entry.path.as_os_str().is_empty() {
        "—".to_owned()
    } else {
        entry.path.display().to_string()
    };
    div()
        .flex()
        .items_center()
        .gap_2()
        .py(px(4.))
        .child(
            div()
                .w(px(82.))
                .flex_none()
                .px_2()
                .py(px(2.))
                .rounded(px(6.))
                .border_1()
                .border_color(border)
                .bg(bg)
                .text_center()
                .text_xs()
                .font_weight(FontWeight::SEMIBOLD)
                .text_color(fg)
                .child(badge),
        )
        .child(
            div()
                .w(px(128.))
                .flex_none()
                .text_xs()
                .font_weight(FontWeight::SEMIBOLD)
                .text_color(white(0.90))
                .child(label),
        )
        .child(
            div()
                .flex_1()
                .min_w_0()
                .text_xs()
                .text_color(white(0.64))
                .truncate()
                .child(if entry.state == HealthState::Present {
                    path_str
                } else {
                    hint.to_owned()
                }),
        )
}

/// Render the installation health monitor card with Open Folder and explicit recovery actions.
pub fn render_installation_health(
    health: Option<&InstallationHealth>,
    idle: bool,
    managed_engine: bool,
    in_flight: bool,
    on_action: impl Fn(HealthPanelAction, &mut Window, &mut App) + Clone + 'static,
) -> Div {
    let make = |action: HealthPanelAction| {
        let cb = on_action.clone();
        move |w: &mut Window, cx: &mut App| cb(action.clone(), w, cx)
    };

    let stale = health.is_some_and(|h| h.registration == HealthState::StaleRegistration);

    let mut body = div().flex().flex_col().gap_1();
    if let Some(h) = health {
        let manual_assets_present = h.assets.state == HealthState::Present;
        body = body
            .child(health_row("Assets", &h.assets, false))
            .child(health_row("Startup scene", &h.startup_scene, false))
            .child(health_row("Integrity manifest", &h.integrity_manifest, manual_assets_present))
            .child(health_row("Active engine", &h.engine, false));
        if h.companion.state != HealthState::Unsupported {
            body = body.child(health_row("SDL3.dll", &h.companion, false));
        }
        if h.legacy.state != HealthState::Unsupported {
            body = body.child(health_row("Legacy engine", &h.legacy, false));
        }
    } else {
        body = body.child(
            div()
                .text_xs()
                .text_color(white(0.62))
                .child(if in_flight {
                    "Checking installation health…"
                } else {
                    "No health snapshot yet. Click Refresh to inspect known paths."
                }),
        );
    }

    let folder_buttons = div()
        .flex()
        .flex_wrap()
        .gap_2()
        .child(pill_btn("hlth-open-assets", "Open Assets", true, false, make(HealthPanelAction::OpenFolder(FolderKind::Assets))))
        .child(pill_btn("hlth-open-engine", "Open Engine", true, false, make(HealthPanelAction::OpenFolder(FolderKind::Engine))))
        .child(pill_btn("hlth-open-legacy", "Open Legacy", true, false, make(HealthPanelAction::OpenFolder(FolderKind::Legacy))))
        .child(pill_btn("hlth-open-instance", "Open Instance", true, false, make(HealthPanelAction::OpenFolder(FolderKind::Instance))))
        .child(pill_btn("hlth-open-saves", "Open Saves", true, false, make(HealthPanelAction::OpenFolder(FolderKind::Saves))))
        .child(pill_btn("hlth-open-mods", "Open Mods", true, false, make(HealthPanelAction::OpenFolder(FolderKind::Mods))))
        .child(pill_btn("hlth-open-diag", "Open Diagnostics", true, false, make(HealthPanelAction::OpenFolder(FolderKind::Diagnostics))));

    let action_buttons = div()
        .flex()
        .flex_wrap()
        .gap_2()
        .child(pill_btn("hlth-refresh", if in_flight { "Checking…" } else { "Refresh" }, !in_flight, stale, make(HealthPanelAction::Refresh)))
        .child(pill_btn("hlth-verify-assets", "Verify assets", idle, false, make(HealthPanelAction::VerifyAssets)))
        .child(pill_btn("hlth-verify-engine", "Verify engine", idle, false, make(HealthPanelAction::VerifyEngine)))
        .child(pill_btn("hlth-locate", "Locate", idle, false, make(HealthPanelAction::LocateAssets)))
        .when(managed_engine, |d| {
            d.child(pill_btn("hlth-repair", "Repair engine", idle, false, make(HealthPanelAction::RepairEngine)))
        })
        .child(pill_btn("hlth-reimport", "Reimport", idle, false, make(HealthPanelAction::ReimportAssets)));

    div()
        .flex()
        .flex_col()
        .gap_2()
        .p_3()
        .rounded(px(10.))
        .border_1()
        .border_color(if stale {
            Hsla::from(rgba(0xf3ce9966))
        } else {
            white(0.10)
        })
        .bg(white(0.04))
        .child(
            div()
                .flex()
                .items_center()
                .gap_2()
                .child(
                    div()
                        .text_sm()
                        .font_weight(FontWeight::SEMIBOLD)
                        .child("Installation health"),
                )
                .child(
                    div()
                        .flex_1()
                        .text_xs()
                        .text_color(white(0.55))
                        .child("Read-only metadata check — Present does not claim integrity."),
                ),
        )
        .when(stale, |d| {
            d.child(
                div()
                    .flex()
                    .items_center()
                    .gap_2()
                    .p_2()
                    .rounded(px(8.))
                    .border_1()
                    .border_color(rgba(0xf3ce9966))
                    .bg(rgba(0xf3ce991c))
                    .child(
                        div()
                            .flex_1()
                            .text_xs()
                            .text_color(rgb(0xf3ce99))
                            .child("Library metadata changed externally. Reload to avoid stale state."),
                    )
                    .child(pill_btn(
                        "hlth-reload",
                        "Reload library",
                        idle,
                        true,
                        make(HealthPanelAction::ReloadLibrary),
                    )),
            )
        })
        .child(body)
        .child(action_buttons)
        .child(folder_buttons)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn dummy_health(selected: usize, reg: HealthState) -> InstallationHealth {
        let e = HealthEntry {
            path: PathBuf::from("/tmp/x"),
            state: HealthState::Present,
            size: None,
            modified_ns: None,
        };
        InstallationHealth {
            assets: e.clone(),
            startup_scene: e.clone(),
            integrity_manifest: e.clone(),
            engine: e.clone(),
            companion: e.clone(),
            legacy: e,
            registration: reg,
            selected,
        }
    }

    #[::core::prelude::rust_2024::test]
    fn single_flight_and_revision_discard_stale_snapshots() {
        let mut mon = HealthMonitorState::default();
        let rev0 = mon.try_begin().unwrap();
        assert!(mon.try_begin().is_none());
        assert!(mon.queued);

        // User switches selection before the first worker returns.
        mon.bump_revision();
        let (accepted, run_queued) = mon.finish(0, rev0, 1, dummy_health(0, HealthState::Present));
        assert!(!accepted);
        assert!(run_queued);
        assert!(mon.current_for(1).is_none());

        // Fresh check matching new selection & revision is accepted.
        let rev1 = mon.try_begin().unwrap();
        let (accepted2, _) = mon.finish(1, rev1, 1, dummy_health(1, HealthState::StaleRegistration));
        assert!(accepted2);
        assert!(mon.has_stale_registration(1));
    }

    #[::core::prelude::rust_2024::test]
    fn current_for_drops_stale_same_profile_revision() {
        let mut mon = HealthMonitorState::default();
        let rev0 = mon.try_begin().unwrap();
        let (accepted, _) = mon.finish(0, rev0, 0, dummy_health(0, HealthState::Present));
        assert!(accepted);
        assert!(mon.current_for(0).is_some());

        // Same profile index (0), new revision: stale snapshot MUST NOT be returned on read.
        mon.bump_revision();
        assert!(mon.current_for(0).is_none());
        assert!(!mon.has_stale_registration(0));

        // Fresh snapshot matching new revision becomes readable again.
        let rev1 = mon.try_begin().unwrap();
        let (accepted2, _) = mon.finish(0, rev1, 0, dummy_health(0, HealthState::Present));
        assert!(accepted2);
        assert!(mon.current_for(0).is_some());
    }

    #[::core::prelude::rust_2024::test]
    fn post_save_revision_drops_presave_stale_registration() {
        let mut mon = HealthMonitorState::default();
        // Pre-save health refresh started for profile 0 (Nightly).
        let pre_save_rev = mon.try_begin().unwrap();
        // User switches Nightly -> Light in-app: save completes, revision bumps, refresh queued.
        let post_save_rev = mon.bump_revision();
        assert!(mon.try_begin().is_none());
        assert!(mon.queued);
        // Pre-save worker returns StaleRegistration because our own save updated library.json.
        let (accepted_stale, run_queued) =
            mon.finish(0, pre_save_rev, 0, dummy_health(0, HealthState::StaleRegistration));
        assert!(!accepted_stale);
        assert!(run_queued);
        assert!(!mon.has_stale_registration(0));
        // Queued refresh runs with post-save Library snapshot and succeeds cleanly.
        let rev = mon.try_begin().unwrap();
        assert_eq!(rev, post_save_rev);
        let (accepted_fresh, _) =
            mon.finish(0, rev, 0, dummy_health(0, HealthState::Present));
        assert!(accepted_fresh);
        assert!(!mon.has_stale_registration(0));
        assert!(mon.current_for(0).is_some());
    }

    #[::core::prelude::rust_2024::test]
    fn nearest_existing_parent_falls_back_cleanly() {
        let root = std::env::temp_dir().join(format!("waygate-parent-test-{}", std::process::id()));
        let _ = std::fs::create_dir_all(&root);
        let missing = root.join("does/not/exist/assets");
        assert_eq!(nearest_existing_parent(&missing), Some(root.clone()));
        assert_eq!(nearest_existing_parent(Path::new("")), None);
        let _ = std::fs::remove_dir_all(&root);
    }
}
