// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

//! Graphics compatibility presentation component for Waygate 0.2.
//!
//! Displays detected renderer capabilities, unavailable backend reasons,
//! recommendations, and explicit warnings when the user manually overrides
//! the recommended renderer.

use crate::engine_settings::Renderer;
use crate::horizon::white;
use gpui::{prelude::*, *};

/// Availability classification for a single renderer backend.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RendererCapability {
    pub renderer: Renderer,
    pub available: bool,
    pub recommended: bool,
    pub reason: Option<String>,
    pub detail: String,
}

/// Complete capability report passed from backend probing to the UI.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct GraphicsCompatReport {
    pub adapter_name: Option<String>,
    pub driver_summary: Option<String>,
    pub capabilities: Vec<RendererCapability>,
    pub recommendation_note: String,
}

impl GraphicsCompatReport {
    /// Return a warning if the user manually selected a non-recommended or unavailable renderer.
    pub fn manual_selection_warning(&self, selected: Renderer) -> Option<String> {
        let cap = self.capabilities.iter().find(|c| c.renderer == selected)?;
        if !cap.available {
            return Some(format!(
                "{} is reported as unavailable{}. Launching with it may fail.",
                selected.label(),
                cap.reason
                    .as_deref()
                    .map(|r| format!(" ({r})"))
                    .unwrap_or_default()
            ));
        }
        if !cap.recommended
            && let Some(rec) = self.capabilities.iter().find(|c| c.recommended && c.available)
        {
            return Some(format!(
                "Manual override active: {} is selected instead of the recommended {} backend.",
                selected.label(),
                rec.renderer.label()
            ));
        }
        None
    }
}

/// Render the graphics compatibility presentation card.
pub fn render_graphics_compat(report: &GraphicsCompatReport, selected: Renderer) -> Div {
    let warning = report.manual_selection_warning(selected);

    let mut rows = div().flex().flex_col().gap_2();
    for cap in &report.capabilities {
        let (badge, fg, bg, border) = if !cap.available {
            ("UNAVAILABLE", rgb(0xf09292), rgba(0xd96b6b24), rgba(0xd96b6b66))
        } else if cap.recommended {
            ("RECOMMENDED", rgb(0x85d1b7), rgba(0x85d1b71f), rgba(0x85d1b755))
        } else {
            ("AVAILABLE", rgb(0xc4cee0), rgba(0xffffff10), rgba(0xffffff22))
        };

        let is_selected = cap.renderer == selected;
        rows = rows.child(
            div()
                .flex()
                .flex_col()
                .gap_1()
                .p_3()
                .rounded(px(9.))
                .border_1()
                .border_color(if is_selected {
                    Hsla::from(rgba(0xf3ce9988))
                } else {
                    white(0.08)
                })
                .bg(white(if is_selected { 0.06 } else { 0.035 }))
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
                                .child(badge),
                        )
                        .child(
                            div()
                                .text_sm()
                                .font_weight(FontWeight::SEMIBOLD)
                                .child(if is_selected {
                                    format!("{} (Selected)", cap.renderer.label())
                                } else {
                                    cap.renderer.label().to_owned()
                                }),
                        ),
                )
                .when(!cap.detail.is_empty(), |d| {
                    d.child(div().text_xs().text_color(white(0.70)).child(cap.detail.clone()))
                })
                .when_some(cap.reason.as_ref().filter(|_| !cap.available), |d, reason| {
                    d.child(
                        div()
                            .text_xs()
                            .text_color(rgb(0xf5c2c2))
                            .child(format!("Reason: {reason}")),
                    )
                }),
        );
    }

    div()
        .flex()
        .flex_col()
        .gap_2()
        .pt_3()
        .when(report.adapter_name.is_some() || report.driver_summary.is_some(), |d| {
            let line = match (&report.adapter_name, &report.driver_summary) {
                (Some(a), Some(drv)) => format!("{a} · {drv}"),
                (Some(a), None) => a.clone(),
                (None, Some(drv)) => drv.clone(),
                (None, None) => String::new(),
            };
            d.child(div().text_xs().text_color(white(0.65)).child(line))
        })
        .when(!report.recommendation_note.is_empty(), |d| {
            d.child(
                div()
                    .text_xs()
                    .text_color(rgb(0x85d1b7))
                    .child(report.recommendation_note.clone()),
            )
        })
        .when_some(warning, |d, warn| {
            d.child(
                div()
                    .p_3()
                    .rounded(px(9.))
                    .border_1()
                    .border_color(rgba(0xf3ce9966))
                    .bg(rgba(0xf3ce991c))
                    .text_xs()
                    .text_color(rgb(0xf3ce99))
                    .child(warn),
            )
        })
        .child(rows)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[::core::prelude::rust_2024::test]
    fn warns_on_unavailable_or_non_recommended_selection() {
        let report = GraphicsCompatReport {
            adapter_name: Some("Test GPU".into()),
            driver_summary: None,
            capabilities: vec![
                RendererCapability {
                    renderer: Renderer::Vulkan,
                    available: true,
                    recommended: true,
                    reason: None,
                    detail: "Vulkan 1.3".into(),
                },
                RendererCapability {
                    renderer: Renderer::Es1,
                    available: true,
                    recommended: false,
                    reason: None,
                    detail: "Fixed-function fallback".into(),
                },
                RendererCapability {
                    renderer: Renderer::Gl3,
                    available: false,
                    recommended: false,
                    reason: Some("Missing core profile".into()),
                    detail: "Deprecated".into(),
                },
            ],
            recommendation_note: "Vulkan is recommended.".into(),
        };
        assert!(report.manual_selection_warning(Renderer::Vulkan).is_none());
        assert!(
            report
                .manual_selection_warning(Renderer::Es1)
                .unwrap()
                .contains("Manual override")
        );
        assert!(
            report
                .manual_selection_warning(Renderer::Gl3)
                .unwrap()
                .contains("unavailable")
        );
    }
}

// Report observed success only. A driver string by itself proves no backend works.
pub(super) fn last_session(log: &std::path::Path) -> Option<GraphicsCompatReport> {
    use std::io::Read;
    let mut text = Vec::new();
    std::fs::File::open(log).ok()?.take(256 * 1024).read_to_end(&mut text).ok()?;
    let text = String::from_utf8_lossy(&text);
    let launch = text.lines().next()?.strip_prefix("Launch ")?.split_whitespace().next()?;
    let mut renderer = None;
    let mut report = GraphicsCompatReport::default();
    for line in text.lines() {
        if let Some(gpu) = line.strip_prefix("[GL] GPU=") {
            if let Some((name, details)) = gpu.split_once(" vendor=") {
                report.adapter_name = Some(name.into());
                report.driver_summary = Some(details.split(" GLSL=").next()?.into());
            }
        } else if let Some(name) = line.strip_prefix("[INFO] [Vulkan] physical device: ") {
            report.adapter_name = Some(name.into());
        }
        let Some(raw) = line.strip_prefix("RCSP/1 startup-v1 ") else { continue };
        let Ok(event) = serde_json::from_str::<serde_json::Value>(raw) else {continue};
        if event["id"] != launch {continue;}
        if event["phase"] == "renderer" {
            renderer = Renderer::parse(event["renderer"].as_str()?);
        }
        if event["phase"] == "first-frame" {
            report.capabilities.push(RendererCapability {
                renderer: renderer?, available: true, recommended: false, reason: None,
                detail: "Presented a frame in the last session.".into()
            });
            report.recommendation_note = "Other renderers have not been tested in this session.".into();
            return Some(report);
        }
    }
    None
}
