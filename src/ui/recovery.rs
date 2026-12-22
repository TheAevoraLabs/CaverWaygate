// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

//! Native GPUI Launch Recovery Manager interface.
//!
//! Consumes a backend-supplied [`DiagnosticReport`] and emits explicit user-chosen
//! recovery action IDs. Contains no recovery policy or launch orchestration logic.

use super::diagnostics::{CheckStatus, DiagnosticCheck, DiagnosticReport, RecoveryActionDescriptor};
use crate::horizon::white;
use gpui::{prelude::*, *};

/// View state owned by `Home` for the Launch Recovery Manager overlay.
#[derive(Clone, Debug, Default)]
pub struct RecoveryUiState {
    pub report: Option<DiagnosticReport>,
    pub details_expanded: bool,
    pub redact_paths: bool,
    /// Requires a deliberate second step before exporting or copying unredacted paths.
    pub unredacted_confirmed: bool,
    pub status_note: Option<String>,
}

impl RecoveryUiState {
    pub fn open(&mut self, report: DiagnosticReport) {
        self.report = Some(report);
        self.details_expanded = false;
        self.redact_paths = true;
        self.unredacted_confirmed = false;
        self.status_note = None;
    }

    pub fn close(&mut self) {
        self.report = None;
        self.details_expanded = false;
        self.unredacted_confirmed = false;
        self.status_note = None;
    }

    pub fn is_open(&self) -> bool {
        self.report.is_some()
    }
}

/// User actions emitted by the Recovery Manager UI.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum RecoveryUiEvent {
    Close,
    ToggleDetails,
    ToggleRedaction,
    CopyReport,
    ExportPlain,
    ExportJson,
    InvokeAction(String),
}

fn status_colors(status: CheckStatus) -> (Rgba, Rgba, Rgba) {
    match status {
        CheckStatus::Passed => (rgb(0x85d1b7), rgba(0x85d1b71f), rgba(0x85d1b755)),
        CheckStatus::Warning => (rgb(0xf3ce99), rgba(0xf3ce991f), rgba(0xf3ce9955)),
        CheckStatus::Failed => (rgb(0xf09292), rgba(0xd96b6b24), rgba(0xd96b6b66)),
        CheckStatus::Skipped => (rgb(0xa3adc2), rgba(0xffffff10), rgba(0xffffff22)),
    }
}

/// Display-only wrapping for unusually long path/error tokens. The report
/// and copy/export retain original text.
pub fn readable_text(value: &str) -> String {
    let mut result = String::with_capacity(value.len());
    let mut run = 0usize;
    for ch in value.chars() {
        if ch.is_whitespace() { run = 0; }
        else if run >= 28 { result.push('\u{200b}'); run = 0; }
        result.push(ch);
        if !ch.is_whitespace() { run += 1; }
    }
    result
}

fn render_check_row(check: &DiagnosticCheck, redact: bool) -> Div {
    let (fg, bg, border) = status_colors(check.status);
    let summary = if redact {
        super::diagnostics::redact_text(&check.summary)
    } else {
        check.summary.clone()
    };
    let detail = check.technical_detail.as_deref().map(|d| {
        if redact {
            super::diagnostics::redact_text(d)
        } else {
            d.to_owned()
        }
    });
    div()
        .flex()
        .flex_col()
        .gap_1()
        .flex_none().min_w_0().w_full()
        .p_3()
        .rounded(px(10.))
        .border_1()
        .border_color(white(0.08))
        .bg(white(0.04))
        .child(
            div()
                .flex()
                .items_center()
                .gap_2()
                .flex_wrap()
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
                        .child(check.status.badge()),
                )
                .child(
                    div()
                        .text_sm()
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(white(0.95))
                        .min_w_0().child(readable_text(&check.title)),
                ),
        )
        .child(
            div()
                .text_xs()
                .text_color(white(0.75))
                .min_w_0().w_full().child(readable_text(&summary)),
        )
        .when_some(detail.filter(|s| !s.is_empty()), |d, text| {
            d.child(
                div()
                    .mt_1()
                    .text_xs()
                    .font_family("monospace")
                    .text_color(rgb(0xabc7dc))
                    .min_w_0().w_full().child(readable_text(&text)),
            )
        })
}

fn action_pill(
    id: impl Into<SharedString>,
    label: impl Into<SharedString>,
    primary: bool,
    destructive: bool,
) -> Stateful<Div> {
    let (bg, border, fg): (Hsla, Hsla, Hsla) = if primary {
        (
            rgba(0xf3cb91ee).into(),
            rgba(0xf3cf95ff).into(),
            rgb(0x251627).into(),
        )
    } else if destructive {
        (
            rgba(0x9e364044).into(),
            rgba(0xd96b6b88).into(),
            rgb(0xf5c2c2).into(),
        )
    } else {
        (white(0.07), white(0.14), rgb(0xeaeaf2).into())
    };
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
        .border_color(border)
        .bg(bg)
        .text_xs()
        .font_weight(FontWeight::SEMIBOLD)
        .text_color(fg)
        .cursor_pointer()
        .hover(|s| s.opacity(0.9))
        .child(label.into())
}

/// Build a [`DiagnosticReport`] purely from an accepted immutable [`InstallationHealth`] snapshot.
/// Performs zero filesystem I/O so it is safe on the GPUI thread.
pub fn report_from_health_snapshot(
    health: &crate::installation_health::InstallationHealth,
    reason: &str,
    waygate_version: &str,
    profile_name: &str,
    runtime_label: &str,
    managed_engine: bool,
    timestamp: String,
) -> DiagnosticReport {
    use crate::installation_health::HealthState;
    let map_status = |st: HealthState| match st {
        HealthState::Present => CheckStatus::Passed,
        HealthState::Unverified | HealthState::Changed | HealthState::StaleRegistration | HealthState::Busy => {
            CheckStatus::Warning
        }
        HealthState::Missing | HealthState::NotFile | HealthState::Unreadable | HealthState::Unconfigured => {
            CheckStatus::Failed
        }
        HealthState::Unsupported => CheckStatus::Skipped,
    };
    let mut actions = Vec::new();
    let asset_bad = matches!(
        health.assets.state,
        HealthState::Missing | HealthState::NotFile | HealthState::Unreadable
    ) || matches!(
        health.startup_scene.state,
        HealthState::Missing | HealthState::NotFile | HealthState::Unreadable
    );
    let engine_bad = matches!(
        health.engine.state,
        HealthState::Missing
            | HealthState::NotFile
            | HealthState::Unreadable
            | HealthState::Changed
            | HealthState::Unverified
    );
    if asset_bad {
        actions.push(RecoveryActionDescriptor {
            id: "open_asset_settings".into(),
            label: "Manage assets".into(),
            description: "Locate, verify, or reimport Swordigo resources.".into(),
            primary: true,
            destructive: false,
        });
    }
    if engine_bad {
        if managed_engine {
            actions.push(RecoveryActionDescriptor {
                id: "repair_engine".into(),
                label: "Repair managed engine".into(),
                description: "Reinstall the managed engine executable.".into(),
                primary: !asset_bad,
                destructive: false,
            });
        }
        actions.push(RecoveryActionDescriptor {
            id: "open_engine_settings".into(),
            label: "Engine settings".into(),
            description: "Review or re-register the selected engine.".into(),
            primary: !asset_bad && !managed_engine,
            destructive: false,
        });
    }
    if actions.is_empty() {
        actions.push(RecoveryActionDescriptor {
            id: "open_engine_settings".into(),
            label: "Engine settings".into(),
            description: "Review runtime and registration status.".into(),
            primary: true,
            destructive: false,
        });
    }
    DiagnosticReport {
        title: "Launch requires attention".into(),
        explanation: reason.to_owned(),
        timestamp,
        waygate_version: waygate_version.to_owned(),
        profile_name: profile_name.to_owned(),
        runtime_label: runtime_label.to_owned(),
        checks: vec![
            DiagnosticCheck {
                id: "registration".into(),
                title: "Library registration".into(),
                status: map_status(health.registration),
                summary: format!("{:?}", health.registration),
                technical_detail: None,
            },
            DiagnosticCheck {
                id: "assets".into(),
                title: "Startup scene (menu.scene)".into(),
                status: map_status(health.startup_scene.state),
                summary: format!("{:?}", health.startup_scene.state),
                technical_detail: Some(health.startup_scene.path.display().to_string()),
            },
            DiagnosticCheck {
                id: "engine".into(),
                title: "Engine executable".into(),
                status: map_status(health.engine.state),
                summary: format!("{:?}", health.engine.state),
                technical_detail: Some(health.engine.path.display().to_string()),
            },
        ],
        actions,
        technical_log: reason.to_owned(),
    }
}

/// Render the Launch Recovery Manager modal overlay.
pub fn render_recovery_overlay(
    state: &RecoveryUiState,
    report: &DiagnosticReport,
    on_event: impl Fn(RecoveryUiEvent, &mut Window, &mut App) + Clone + 'static,
) -> Div {
    let passed = report.passed_count();
    let warnings = report.warning_count();
    let failed = report.failed_count();

    let explanation = if state.redact_paths {
        super::diagnostics::redact_text(&report.explanation)
    } else {
        report.explanation.clone()
    };

    let tech_log = if state.redact_paths {
        super::diagnostics::redact_text(&report.technical_log)
    } else {
        report.technical_log.clone()
    };

    let mut checks_list = div()
        .id("recovery-checks-list")
        .w_full().min_w_0()
        .flex_none()
        .flex()
        .flex_col()
        .gap_2();
    for check in &report.checks {
        checks_list = checks_list.child(render_check_row(check, state.redact_paths));
    }

    let mut recovery_actions = div().flex().flex_none().flex_wrap().gap_2();
    for act in &report.actions {
        let cb = on_event.clone();
        let action_id = act.id.clone();
        recovery_actions = recovery_actions.child(
            action_pill(
                format!("recovery-act-{}", act.id),
                act.label.clone(),
                act.primary,
                act.destructive,
            )
            .on_click(move |_, w, cx| cb(RecoveryUiEvent::InvokeAction(action_id.clone()), w, cx)),
        );
    }

    let cb_details = on_event.clone();
    let cb_redact = on_event.clone();
    let cb_copy = on_event.clone();
    let cb_export_txt = on_event.clone();
    let cb_export_json = on_event.clone();
    let cb_close = on_event;

    div()
        .absolute()
        .inset_0()
        .occlude()
        .flex()
        .items_center()
        .justify_center()
        .p_3()
        .bg(gpui::black().opacity(0.76))
        .child(
            div()
                .id("recovery-dialog")
                .flex()
                .flex_col()
                .gap_3()
                .w_full().min_w_0()
                .max_w(px(680.))
                .max_h(relative(0.96))
                .overflow_y_scroll()
                .p_4()
                .rounded(px(16.))
                .border_1()
                .border_color(rgb(0x7c6140))
                .bg(rgb(0x181a2a))
                .shadow_lg()
                .child(
                    div()
                        .flex()
                        .items_start()
                        .flex_wrap()
                        .gap_3()
                        .child(
                            div()
                                .w_full().min_w_0()
                                .flex()
                                .flex_col()
                                .gap_1()
                                .child(
                                    div()
                                        .text_xs()
                                        .font_weight(FontWeight::SEMIBOLD)
                                        .text_color(rgb(0xf3ce99))
                                        .child("LAUNCH RECOVERY MANAGER"),
                                )
                                .child(
                                    div()
                                        .text_xl()
                                        .font_weight(FontWeight::SEMIBOLD)
                                        .text_color(white(0.98))
                                        .child(readable_text(&report.title)),
                                )
                                .child(
                                    div()
                                        .text_sm()
                                        .text_color(white(0.76))
                                        .child(readable_text(&explanation)),
                                ),
                        )
                        .child(
                            div()
                                .text_xs()
                                .font_weight(FontWeight::SEMIBOLD)
                                .text_color(white(0.60))
                                .child(format!("{passed} pass · {warnings} warn · {failed} fail")),
                        ),
                )
                .when(!report.checks.is_empty(), |d| d.child(checks_list))
                .when(!report.actions.is_empty(), |d| {
                    d.child(
                        div()
                            .flex()
                            .flex_col()
                            .gap_2()
                            .child(
                                div()
                                    .text_xs()
                                    .font_weight(FontWeight::SEMIBOLD)
                                    .text_color(white(0.65))
                                    .child("RECOVERY ACTIONS"),
                            )
                            .child(recovery_actions),
                    )
                })
                .child(
                    div()
                        .flex()
                        .flex_col()
                        .gap_2()
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .flex_wrap()
                                .gap_2()
                                .child(
                                    action_pill(
                                        "recovery-toggle-details",
                                        if state.details_expanded {
                                            "Hide technical details"
                                        } else {
                                            "Show technical details"
                                        },
                                        false,
                                        false,
                                    )
                                    .on_click(move |_, w, cx| {
                                        cb_details(RecoveryUiEvent::ToggleDetails, w, cx)
                                    }),
                                )
                                .child(
                                    action_pill(
                                        "recovery-toggle-redact",
                                        if state.redact_paths {
                                            "Paths redacted: On"
                                        } else {
                                            "Unredacted (opt-in active)"
                                        },
                                        false,
                                        !state.redact_paths,
                                    )
                                    .on_click(move |_, w, cx| {
                                        cb_redact(RecoveryUiEvent::ToggleRedaction, w, cx)
                                    }),
                                ),
                        )
                        .when(!state.redact_paths, |d| {
                            d.child(
                                div()
                                    .text_xs()
                                    .text_color(rgb(0xf3ce99))
                                    .child("Warning: unredacted copy/export may expose personal filesystem paths."),
                            )
                        })
                        .when(state.details_expanded, |d| {
                            d.child(
                                div()
                                    .id("recovery-tech-log")
                                    .max_h(px(140.))
                                    .overflow_y_scroll()
                                    .p_3()
                                    .rounded(px(9.))
                                    .border_1()
                                    .border_color(white(0.08))
                                    .bg(rgba(0x0d0f1bcc))
                                    .text_xs()
                                    .font_family("monospace")
                                    .text_color(rgb(0xabc7dc))
                                    .child(if tech_log.is_empty() {
                                        "No technical log output captured.".to_owned()
                                    } else {
                                        readable_text(&tech_log)
                                    }),
                            )
                        }),
                )
                .when_some(state.status_note.as_ref(), |d, note| {
                    d.child(div().text_xs().text_color(rgb(0x85d1b7)).child(note.clone()))
                })
                .child(
                    div()
                        .flex()
                        .items_center()
                        .flex_wrap()
                        .gap_2()
                        .pt_1()
                        .child(
                            action_pill("recovery-copy", "Copy report", false, false)
                                .on_click(move |_, w, cx| {
                                    cb_copy(RecoveryUiEvent::CopyReport, w, cx)
                                }),
                        )
                        .child(
                            action_pill("recovery-export-txt", "Export TXT", false, false)
                                .on_click(move |_, w, cx| {
                                    cb_export_txt(RecoveryUiEvent::ExportPlain, w, cx)
                                }),
                        )
                        .child(
                            action_pill("recovery-export-json", "Export JSON", false, false)
                                .on_click(move |_, w, cx| {
                                    cb_export_json(RecoveryUiEvent::ExportJson, w, cx)
                                }),
                        )
                        .child(div().flex_1())
                        .child(
                            action_pill("recovery-close", "Close", false, false)
                                .on_click(move |_, w, cx| {
                                    cb_close(RecoveryUiEvent::Close, w, cx)
                                }),
                        ),
                ),
        )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[::core::prelude::rust_2024::test]
    fn recovery_state_open_and_close_resets_flags() {
        let mut state = RecoveryUiState::default();
        assert!(!state.is_open());
        state.open(DiagnosticReport {
            title: "Test".into(),
            explanation: "Detail".into(),
            timestamp: "now".into(),
            waygate_version: "0.2".into(),
            profile_name: "Vanilla".into(),
            runtime_label: "Nightly".into(),
            checks: Vec::new(),
            actions: Vec::new(),
            technical_log: String::new(),
        });
        assert!(state.is_open());
        assert!(state.redact_paths);
        assert!(!state.details_expanded);
        state.details_expanded = true;
        state.close();
        assert!(!state.is_open());
        assert!(!state.details_expanded);
    }
}
