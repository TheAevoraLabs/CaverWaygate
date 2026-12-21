// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

//! Detailed import progress reporting UI.
//!
//! Renders discovery, extraction, validation, and actionable error states from
//! backend-emitted [`ImportProgressSnapshot`] updates.

use super::diagnostics::format_bytes;
use crate::horizon::white;
use gpui::{prelude::*, *};

/// Current phase of an import operation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ImportPhase {
    Idle,
    Discovering,
    Extracting,
    Validating,
    Completed,
    Failed,
}

impl ImportPhase {
    pub fn label(self) -> &'static str {
        match self {
            Self::Idle => "Ready",
            Self::Discovering => "Discovering package contents",
            Self::Extracting => "Extracting files",
            Self::Validating => "Validating imported resources",
            Self::Completed => "Import complete",
            Self::Failed => "Import failed",
        }
    }

    fn accent(self) -> Rgba {
        match self {
            Self::Idle => rgb(0xa3adc2),
            Self::Discovering | Self::Validating => rgb(0xf3ce99),
            Self::Extracting => rgb(0x88b8f2),
            Self::Completed => rgb(0x85d1b7),
            Self::Failed => rgb(0xf09292),
        }
    }
}

/// Actionable import error details.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ImportErrorInfo {
    pub summary: String,
    pub hint: String,
    pub technical: Option<String>,
}

/// Progress snapshot emitted during import and displayed by [`render_import_progress`].
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ImportProgressSnapshot {
    pub phase: ImportPhase,
    pub source_label: String,
    pub current_item: String,
    pub files_done: usize,
    pub files_total: Option<usize>,
    pub bytes_done: u64,
    pub bytes_total: Option<u64>,
    pub message: String,
    pub error: Option<ImportErrorInfo>,
    pub show_error_detail: bool,
}

impl Default for ImportPhase {
    fn default() -> Self {
        Self::Idle
    }
}

impl ImportProgressSnapshot {
    pub fn fraction(&self) -> Option<f32> {
        if let Some(total) = self.bytes_total
            && total > 0
        {
            return Some((self.bytes_done as f32 / total as f32).clamp(0.0, 1.0));
        }
        if let Some(total) = self.files_total
            && total > 0
        {
            return Some((self.files_done as f32 / total as f32).clamp(0.0, 1.0));
        }
        None
    }

    pub fn is_visible(&self) -> bool {
        self.phase != ImportPhase::Idle
    }

    pub fn stats_text(&self) -> String {
        let files = match self.files_total {
            Some(total) => format!("{} / {} files", self.files_done, total),
            None if self.files_done > 0 => format!("{} files", self.files_done),
            None => String::new(),
        };
        let bytes = match self.bytes_total {
            Some(total) => format!("{} / {}", format_bytes(self.bytes_done), format_bytes(total)),
            None if self.bytes_done > 0 => format_bytes(self.bytes_done),
            None => String::new(),
        };
        match (files.is_empty(), bytes.is_empty()) {
            (false, false) => format!("{files} · {bytes}"),
            (false, true) => files,
            (true, false) => bytes,
            (true, true) => String::new(),
        }
    }
}

/// Render a compact, informative import progress card.
pub fn render_import_progress(
    snap: &ImportProgressSnapshot,
    on_dismiss: impl Fn(&mut Window, &mut App) + 'static,
    on_toggle_detail: impl Fn(&mut Window, &mut App) + 'static,
) -> Div {
    let accent = snap.phase.accent();
    let stats = snap.stats_text();
    let bar_pct = snap.fraction().unwrap_or(0.0);
    let show_bar = matches!(
        snap.phase,
        ImportPhase::Discovering | ImportPhase::Extracting | ImportPhase::Validating
    );
    let can_dismiss = matches!(snap.phase, ImportPhase::Completed | ImportPhase::Failed);

    div()
        .flex()
        .flex_col()
        .gap_2()
        .p_3()
        .rounded(px(12.))
        .border_1()
        .border_color(white(0.12))
        .bg(rgba(0x16192ae6))
        .child(
            div()
                .flex()
                .items_center()
                .gap_2()
                .child(div().size(px(8.)).rounded_full().bg(accent))
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .text_sm()
                        .font_weight(FontWeight::SEMIBOLD)
                        .truncate()
                        .child(if snap.source_label.is_empty() {
                            snap.phase.label().to_owned()
                        } else {
                            format!("{} — {}", snap.phase.label(), snap.source_label)
                        }),
                )
                .when(!stats.is_empty(), |d| {
                    d.child(
                        div()
                            .text_xs()
                            .text_color(white(0.70))
                            .child(stats),
                    )
                })
                .when(can_dismiss, |d| {
                    d.child(
                        div()
                            .id("import-progress-dismiss")
                            .px_2()
                            .py(px(2.))
                            .rounded(px(6.))
                            .border_1()
                            .border_color(white(0.14))
                            .bg(white(0.06))
                            .text_xs()
                            .cursor_pointer()
                            .hover(|s| s.bg(white(0.16)))
                            .on_click(move |_, w, cx| on_dismiss(w, cx))
                            .child("Dismiss"),
                    )
                }),
        )
        .when(show_bar, |d| {
            let pct_width = (bar_pct * 100.0).clamp(if snap.fraction().is_some() { 2.0 } else { 18.0 }, 100.0);
            d.child(
                div()
                    .w_full()
                    .h(px(6.))
                    .rounded_full()
                    .overflow_hidden()
                    .bg(white(0.08))
                    .child(
                        div()
                            .h_full()
                            .w(relative(pct_width / 100.0))
                            .rounded_full()
                            .bg(accent),
                    ),
            )
        })
        .when(!snap.message.is_empty() || !snap.current_item.is_empty(), |d| {
            d.child(
                div()
                    .text_xs()
                    .text_color(white(0.72))
                    .truncate()
                    .child(if !snap.current_item.is_empty() {
                        snap.current_item.clone()
                    } else {
                        snap.message.clone()
                    }),
            )
        })
        .when_some(snap.error.as_ref(), |d, err| {
            d.child(
                div()
                    .flex()
                    .flex_col()
                    .gap_1()
                    .p_2()
                    .rounded(px(8.))
                    .border_1()
                    .border_color(rgba(0xd96b6b55))
                    .bg(rgba(0xd96b6b1c))
                    .child(
                        div()
                            .text_xs()
                            .font_weight(FontWeight::SEMIBOLD)
                            .text_color(rgb(0xf5c2c2))
                            .child(err.summary.clone()),
                    )
                    .when(!err.hint.is_empty(), |d| {
                        d.child(
                            div()
                                .text_xs()
                                .text_color(white(0.76))
                                .child(err.hint.clone()),
                        )
                    })
                    .when_some(err.technical.as_ref(), |d, tech| {
                        d.child(
                            div()
                                .id("import-err-toggle")
                                .text_xs()
                                .text_color(rgb(0xf3ce99))
                                .cursor_pointer()
                                .on_click(move |_, w, cx| on_toggle_detail(w, cx))
                                .child(if snap.show_error_detail {
                                    "Hide technical error"
                                } else {
                                    "Show technical error"
                                }),
                        )
                        .when(snap.show_error_detail, |d| {
                            d.child(
                                div()
                                    .text_xs()
                                    .font_family("monospace")
                                    .text_color(rgb(0xabc7dc))
                                    .child(super::diagnostics::redact_text(tech)),
                            )
                        })
                    }),
            )
        })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[::core::prelude::rust_2024::test]
    fn fraction_prefers_bytes_then_files() {
        let mut s = ImportProgressSnapshot {
            phase: ImportPhase::Extracting,
            files_done: 5,
            files_total: Some(10),
            bytes_done: 250,
            bytes_total: Some(1000),
            ..Default::default()
        };
        assert_eq!(s.fraction(), Some(0.25));
        s.bytes_total = None;
        assert_eq!(s.fraction(), Some(0.5));
        s.files_total = None;
        assert_eq!(s.fraction(), None);
    }

    #[::core::prelude::rust_2024::test]
    fn stats_text_formats_cleanly() {
        let s = ImportProgressSnapshot {
            phase: ImportPhase::Extracting,
            files_done: 42,
            files_total: Some(100),
            bytes_done: 2048,
            bytes_total: None,
            ..Default::default()
        };
        assert_eq!(s.stats_text(), "42 / 100 files · 2.0 KiB");
    }
}
