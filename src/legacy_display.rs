// SPDX-License-Identifier: GPL-3.0-only

use crate::horizon::{icon, white};
use crate::library::SessionCommand;
use crate::swordfare::Resolution;
use gpui::{prelude::*, *};
use std::sync::mpsc::Sender;

pub(crate) struct LegacyDisplay {
    send: Sender<SessionCommand>,
    focus: FocusHandle,
    fullscreen: bool,
    resolution: Resolution,
    drawable: SharedString,
    failed: bool,
}

pub(crate) fn open(
    cx: &mut App,
    send: Sender<SessionCommand>,
    initial_fullscreen: bool,
    initial_resolution: Resolution,
    pixel_width: u32,
    pixel_height: u32,
) -> gpui::Result<WindowHandle<LegacyDisplay>> {
    let bounds = Bounds::centered(None, size(px(536.), px(456.)), cx);
    cx.open_window(
        WindowOptions {
            window_bounds: Some(WindowBounds::Windowed(bounds)),
            titlebar: Some(TitlebarOptions {
                title: Some("Swordfare · Display".into()),
                ..Default::default()
            }),
            is_resizable: false,
            is_minimizable: false,
            ..Default::default()
        },
        move |window, cx| {
            let view = cx.new(|cx| LegacyDisplay {
                send,
                focus: cx.focus_handle(),
                fullscreen: initial_fullscreen,
                resolution: initial_resolution,
                drawable: format!("{pixel_width} × {pixel_height} px").into(),
                failed: false,
            });
            let focus = view.read(cx).focus.clone();
            focus.focus(window, cx);
            view
        },
    )
}

fn choice(id: &'static str, label: &'static str, active: bool) -> Stateful<Div> {
    div()
        .id(id)
        .flex()
        .flex_1()
        .justify_center()
        .items_center()
        .h(px(38.))
        .rounded(px(9.))
        .text_sm()
        .cursor_pointer()
        .border_1()
        .border_color(if active { rgb(0x8495ea).into() } else { white(0.13) })
        .bg(if active { rgb(0x353f6b).into() } else { white(0.035) })
        .hover(|s| s.bg(white(0.14)))
        .child(label)
}

fn label(heading: &'static str, help: &'static str) -> Div {
    div()
        .flex()
        .flex_col()
        .gap_1()
        .child(div().font_weight(FontWeight::SEMIBOLD).child(heading))
        .child(div().text_sm().text_color(white(0.60)).child(help))
}

impl Render for LegacyDisplay {
    fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        div()
            .id("legacy-display")
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|_, event: &KeyDownEvent, window, _| {
                if event.keystroke.key == "escape" {
                    window.remove_window();
                }
            }))
            .size_full()
            .flex()
            .flex_col()
            .gap_4()
            .p_6()
            .bg(rgb(0x151727))
            .text_color(white(0.96))
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap_3()
                    .child(icon("sliders-horizontal", 24., white(0.90)))
                    .child(
                        div()
                            .flex()
                            .flex_col()
                            .child(div().text_xl().font_weight(FontWeight::SEMIBOLD).child("Display settings"))
                            .child(div().text_sm().text_color(white(0.60)).child("Swordfare · Original Swordigo")),
                    ),
            )
            .child(label("Window mode", "Choose how the game is presented on your desktop."))
            .child(div().flex().gap_2().children([
                choice("legacy-window", "Windowed", !self.fullscreen).on_click(cx.listener(|s, _, _, cx| {
                    s.fullscreen = false;
                    cx.notify();
                })),
                choice("legacy-fullscreen", "Fullscreen", self.fullscreen).on_click(cx.listener(|s, _, _, cx| {
                    s.fullscreen = true;
                    cx.notify();
                })),
            ]))
            .child(label("Game window size", "Auto lets the game size follow the display."))
            .child(div().flex().gap_2().children(
                [
                    ("legacy-auto", "Auto", Resolution::Auto),
                    ("legacy-compact", "640 × 360", Resolution::Compact),
                    ("legacy-default", "960 × 540", Resolution::Default),
                    ("legacy-sharp", "1280 × 720", Resolution::Sharp),
                ]
                .into_iter()
                .map(|(id, title, resolution)| {
                    choice(id, title, self.resolution == resolution).on_click(cx.listener(
                        move |s, _, _, cx| {
                            s.resolution = resolution;
                            cx.notify();
                        },
                    ))
                }),
            ))
            .child(
                div()
                    .flex()
                    .flex_col()
                    .gap_1()
                    .p_3()
                    .rounded(px(10.))
                    .bg(white(0.05))
                    .text_sm()
                    .text_color(white(0.68))
                    .child(format!("Current drawable: {}", self.drawable))
                    .child("Original OpenGL ES 1.1 renderer. No ReCaver shaders or post-processing."),
            )
            .child(
                div()
                    .flex()
                    .justify_end()
                    .items_center()
                    .gap_2()
                    .when(self.failed, |d| d.child(div().flex_1().text_sm().child("Game session is no longer available.")))
                    .child(choice("legacy-cancel", "Cancel", false).flex_none().px_4().on_click(
                        cx.listener(|_, _, window, _| window.remove_window()),
                    ))
                    .child(choice("legacy-apply", "Apply", true).flex_none().px_4().on_click(
                        cx.listener(|s, _, window, cx| {
                            if s.send.send(SessionCommand::LegacyDisplay {
                                fullscreen: s.fullscreen,
                                resolution: s.resolution,
                            }).is_ok() {
                                window.remove_window();
                            } else {
                                s.failed = true;
                                cx.notify();
                            }
                        }),
                    )),
            )
    }
}
