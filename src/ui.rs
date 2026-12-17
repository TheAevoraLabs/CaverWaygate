// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

use crate::library::Library;
use gpui::{prelude::*, *};
use std::sync::mpsc::{Receiver, Sender, channel};
struct Home {
    lib: Library,
    message: String,
    stop: Option<Sender<()>>,
    events: Receiver<String>,
    sender: Sender<String>,
    busy: bool,
}
impl Home {
    fn action(&mut self, key: usize, cx: &mut Context<Self>) {
        if self.busy {
            return;
        }
        if key == 0 {
            self.lib.performance = !self.lib.performance;
        } else if key == 1 {
            if let Some(stop) = &self.stop {
                let _ = stop.send(());
                self.message = "Stopping game".into();
                return;
            }
            let lib = self.lib.clone();
            let events = self.sender.clone();
            let (tx, rx) = channel();
            self.stop = Some(tx);
            self.message = "Starting engine".into();
            std::thread::spawn(move || {
                let result = lib.launch(
                    false,
                    |s| {
                        let _ = events.send(s);
                    },
                    rx,
                );
                let _ = events.send(format!(
                    "!{}",
                    match result {
                        Ok(()) => "Game closed".into(),
                        Err(e) => e.to_string(),
                    }
                ));
            });
            self.watch(cx);
            return;
        } else if self.stop.is_some() {
            return;
        } else if key == 2 {
            let i = self.lib.selected;
            self.lib.profiles[i].light = !self.lib.profiles[i].light;
        } else if key == 3 {
            self.message = match self.lib.backup() {
                Ok(()) => "Save backup created".into(),
                Err(e) => e.to_string(),
            };
            return;
        } else {
            self.lib.selected = key - 4;
        }
        if let Err(e) = self.lib.save() {
            self.message = e.to_string()
        }
    }
    fn watch(&self, cx: &mut Context<Self>) {
        cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor()
                    .timer(std::time::Duration::from_millis(160))
                    .await;
                if !this
                    .update(cx, |s, cx| {
                        while let Ok(e) = s.events.try_recv() {
                            if let Some(msg) = e.strip_prefix('!') {
                                s.stop = None;
                                s.message = msg.into();
                            } else {
                                s.message = if e == "pong" {
                                    "Connected   /   RCSP 1".into()
                                } else {
                                    e
                                };
                            }
                            cx.notify();
                        }
                        s.stop.is_some()
                    })
                    .unwrap_or(false)
                {
                    break;
                }
            }
        })
        .detach();
    }
    fn button(
        &self,
        key: usize,
        label: String,
        accent: bool,
        cx: &mut Context<Self>,
    ) -> impl IntoElement {
        div()
            .id(key)
            .cursor_pointer()
            .rounded_lg()
            .px_4()
            .py_3()
            .text_sm()
            .font_weight(FontWeight::SEMIBOLD)
            .bg(if accent {
                rgba(0x76efd5ff)
            } else if self.lib.performance {
                rgba(0x203040ff)
            } else {
                rgba(0xc2ebff16)
            })
            .text_color(if accent { rgb(0x092427) } else { rgb(0xe3edfa) })
            .hover(|s| s.bg(rgb(if accent { 0xacffea } else { 0x364962 })))
            .child(label)
            .on_click(cx.listener(move |s, _, _, cx| {
                s.action(key, cx);
                cx.notify()
            }))
    }
}
fn tint(a: u32, b: u32) -> Background {
    linear_gradient(
        120.,
        linear_color_stop(rgb(a), 0.),
        linear_color_stop(rgb(b), 1.),
    )
}
impl Render for Home {
    fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let l = &self.lib;
        let p = l.profile();
        let glass = !l.performance;
        let runtime = if p.light { "Light" } else { "Nightly" };
        let panel = if glass {
            rgba(0x11192988)
        } else {
            rgba(0x121c29ff)
        };
        let mut rail = div()
            .flex()
            .flex_col()
            .gap_2()
            .p_5()
            .w(px(244.))
            .bg(panel)
            .child(
                div()
                    .text_xl()
                    .font_weight(FontWeight::BOLD)
                    .text_color(rgb(0x7eead9))
                    .child("◇   WAYGATE"),
            )
            .child(
                div()
                    .mt_8()
                    .mb_2()
                    .text_xs()
                    .text_color(rgb(0x98aabc))
                    .child("GAME PROFILES"),
            );
        for (i, item) in l.profiles.iter().enumerate() {
            rail = rail.child(self.button(i + 4, item.title.clone(), i == l.selected, cx))
        }
        let detail = |title: &str, value: String| {
            div()
                .flex_1()
                .rounded_xl()
                .p_4()
                .bg(panel)
                .child(
                    div()
                        .text_xs()
                        .text_color(rgb(0x9bbacf))
                        .child(title.to_owned()),
                )
                .child(div().mt_2().text_sm().child(value))
        };
        div().id("home").size_full().flex().text_color(rgb(0xf3f7ff)).bg(rgb(0x0d1622))
.when(glass,|d|d.bg(tint(0x132d3b,0x221936)))
.on_drop(cx.listener(|s,paths:&ExternalPaths,_,cx|{
if s.busy||s.stop.is_some(){return}
let items=paths.paths().to_vec();let mut lib=s.lib.clone();s.busy=true;s.message="Importing…".into();cx.notify();
cx.spawn(async move|this,cx|{
let (lib,msg)=cx.background_executor().spawn(async move{
let mut msg="Import complete".to_string();
for p in items{if let Err(e)=lib.import(&p){msg=e.to_string();break}}
(lib,msg)}).await;
let _=this.update(cx,|s,cx|{s.lib=lib;s.message=msg;s.busy=false;cx.notify()});
}).detach();
}))
.child(rail.id("profiles").overflow_y_scroll())
.child(div().p_8().flex_1().flex().flex_col().gap_5().id("body").overflow_y_scroll()
.child(div().flex().justify_between().items_center().child(div().text_sm().child("AEVORA LABS   /   RECAVER")).child(self.button(0,if glass{"Glass  •  On"}else{"Performance"}.into(),false,cx)))
.child(div().p_8().rounded_2xl().border_1().border_color(rgba(0xc2ebff26)).bg(rgb(0x193249)).when(glass,|d|d.bg(tint(0x155352,0x393364)))
.child(div().text_xs().text_color(rgb(0xaeefe0)).child(format!("RECAVER   /   {}",runtime.to_uppercase())))
.child(div().my_5().text_size(px(40.)).font_weight(FontWeight::BOLD).child(p.title.clone()))
.child(div().flex().gap_3().child(self.button(1,if self.stop.is_some(){"Stop game"}else{"▶    Play"}.into(),true,cx)).child(self.button(2,format!("Runtime   ·   {runtime}"),false,cx)).child(self.button(3,"Back up saves".into(),false,cx))))
.child(div().flex().gap_3().child(detail("ENGINE",if l.engines[p.light as usize].is_file(){"Located"}else{"Missing"}.into())).child(detail("MODS",format!("{} selected",p.mods.len()))).child(detail("SAVE LOCATION",format!("Profile {}",l.selected+1))))
.child(div().text_color(rgb(0x85e6d8)).child(self.message.clone()))
.child(div().rounded_xl().bg(panel).p_4().text_sm().child("Drop a ReCaver executable, APK, ZIP, resources or trusted mod folder here. Mods run native code.").child(div().mt_2().text_xs().text_color(rgb(0xa7b9d2)).child(l.dir().display().to_string()))))
    }
}
pub fn run(lib: Library) {
    Application::new().run(move |cx| {
        cx.on_window_closed(|cx| {
            if cx.windows().is_empty() {
                cx.quit()
            }
        })
        .detach();
        let bounds = Bounds::centered(None, size(px(1060.), px(680.)), cx);
        if let Err(err) = cx.open_window(
            WindowOptions {
                window_bounds: Some(WindowBounds::Windowed(bounds)),
                ..Default::default()
            },
            move |_, cx| {
                cx.new(move |_| {
                    let (sender, events) = channel();
                    Home {
                        lib,
                        events,
                        sender,
                        stop: None,
                        message: "Choose a profile to begin".into(),
                        busy: false,
                    }
                })
            },
        ) {
            eprintln!("Cannot open Waygate window: {err}");
            cx.quit();
            return;
        }
        cx.activate(true);
    });
}
