// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

use crate::horizon::{self, icon, white};
use crate::library::Library;
use gpui::{prelude::*, *};
use horizon_launcher_scenery::{glass, scene::Scene};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::{path::PathBuf, sync::Arc};
#[derive(Clone)]
enum CommandUi {
    Play,
    Mode,
    Backup,
    Refresh,
    Install(usize),
    Details(usize),
    LaunchProfile(usize),
    Runtime(bool),
    Renderer,
    Profile(usize),
    Page(usize),
    Toggle(usize),
    Add(PathBuf),
    Restore(PathBuf),
    Duplicate,
    Folder,
    Pick(bool),
}
struct Hint(String);
impl Render for Hint {
    fn render(&mut self, _: &mut Window, _: &mut Context<Self>) -> impl IntoElement {
        div()
            .px_3()
            .py_2()
            .rounded_lg()
            .text_sm()
            .bg(rgb(0x28263f))
            .text_color(white(0.95))
            .shadow_lg()
            .child(self.0.clone())
    }
}
struct Home {
    detail: Option<usize>,
    query: String,
    focus: FocusHandle,
    scene: Entity<Scene>,
    banner: Arc<Image>,
    page: usize,
    log: String,
    elapsed: Option<std::time::Instant>,
    lib: Library,
    message: String,
    stop: Option<Sender<()>>,
    events: Receiver<String>,
    sender: Sender<String>,
    busy: bool,
}
impl Home {
    fn action(&mut self, action: CommandUi, cx: &mut Context<Self>) {
        if self.busy {
            return;
        }
        use CommandUi::*;
        match action {
            Page(i) => {
                if i != self.page {
                    self.query.clear();
                }
                self.page = i;
                if i == 4 && self.lib.catalog.is_empty() {
                    self.action(Refresh, cx);
                }
                self.read_log();
                return;
            }
            Refresh => {
                self.detail = None;
                self.work(cx, |lib| {
                    lib.refresh()?;
                    Ok("Catalog refresh finished")
                });
                return;
            }
            Details(i) => {
                self.detail = if self.detail == Some(i) {
                    None
                } else {
                    Some(i)
                };
                return;
            }
            Folder => {
                cx.reveal_path(&self.lib.dir());
                return;
            }
            Mode => {
                self.lib.performance = !self.lib.performance;
            }
            Play => {
                if let Some(stop) = &self.stop {
                    let _ = stop.send(());
                    self.message = "Stopping game".into();
                    return;
                }
                let lib = self.lib.clone();
                let events = self.sender.clone();
                let (tx, rx) = channel();
                self.stop = Some(tx);
                self.elapsed = Some(std::time::Instant::now());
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
            }
            _ if self.stop.is_some() => {
                self.message = "Stop the game to change profiles".into();
                return;
            }
            Pick(folder) => {
                let paths = cx.prompt_for_paths(PathPromptOptions {
                    files: !folder,
                    directories: folder,
                    multiple: false,
                    prompt: Some("Import".into()),
                });
                cx.spawn(async move |this, cx| {
                    if let Ok(Ok(Some(p))) = paths.await {
                        let _ = this.update(cx, |s, cx| s.import(p, cx));
                    }
                })
                .detach();
                return;
            }
            LaunchProfile(i) => {
                self.lib.selected = i;
                self.page = 0;
                if let Err(e) = self.lib.save() {
                    self.message = e.to_string();
                    return;
                }
                self.action(Play, cx);
                return;
            }
            Install(i) => {
                self.work(cx, move |lib| {
                    lib.install(i)?;
                    if lib.profile().blocked.is_some() {
                        Ok("Added to library · desktop port required")
                    } else {
                        Ok("Installed in a new profile")
                    }
                });
                return;
            }
            Runtime(light) => {
                self.lib.profiles[self.lib.selected].light = light;
            }
            Renderer => {
                let p = &mut self.lib.profiles[self.lib.selected];
                p.vulkan = !p.vulkan;
            }
            Toggle(i) => {
                let p = &mut self.lib.profiles[self.lib.selected];
                if p.disabled.contains(&i) {
                    p.disabled.retain(|n| *n != i)
                } else {
                    p.disabled.push(i)
                }
            }
            Profile(i) => {
                self.lib.selected = i;
                self.page = 0;
                self.message = "Profile selected".into();
            }
            op @ (Backup | Restore(_) | Add(_) | Duplicate) => {
                self.work(cx, move |lib| match op {
                    Backup => {
                        lib.backup()?;
                        Ok("Backup created")
                    }
                    Restore(path) => {
                        lib.fork(Some(&path), None)?;
                        Ok("Restored into a new profile")
                    }
                    Add(m) => {
                        lib.fork(None, Some(m))?;
                        Ok("Created a combined profile")
                    }
                    _ => {
                        lib.fork(None, None)?;
                        Ok("Created a separate profile")
                    }
                });
                return;
            }
        }
        if let Err(e) = self.lib.save() {
            self.message = e.to_string()
        }
    }
    fn work(
        &mut self,
        cx: &mut Context<Self>,
        job: impl FnOnce(&mut Library) -> crate::library::Result<&'static str> + Send + 'static,
    ) {
        if self.busy || self.stop.is_some() {
            return;
        }
        self.busy = true;
        self.message = "Working…".into();
        cx.notify();
        let mut lib = self.lib.clone();
        cx.spawn(async move |this, cx| {
            let (lib, msg) = cx
                .background_executor()
                .spawn(async move {
                    let msg = match job(&mut lib) {
                        Ok(v) => v.to_string(),
                        Err(e) => e.to_string(),
                    };
                    (lib, msg)
                })
                .await;
            let _ = this.update(cx, |s, cx| {
                s.lib = lib;
                s.message = msg;
                s.busy = false;
                cx.notify()
            });
        })
        .detach();
    }
    fn import(&mut self, paths: Vec<PathBuf>, cx: &mut Context<Self>) {
        self.work(cx, move |lib| {
            for path in paths {
                lib.import(&path)?;
            }
            Ok("Import complete")
        })
    }
    fn read_log(&mut self) {
        use std::io::{Read, Seek, SeekFrom};
        self.log.clear();
        if let Ok(mut f) = std::fs::File::open(self.lib.dir().join("engine.log")) {
            let _ = f.seek(SeekFrom::End(-8192));
            let mut bytes = Vec::new();
            let _ = f.take(8192).read_to_end(&mut bytes);
            self.log = String::from_utf8_lossy(&bytes)
                .lines()
                .rev()
                .take(40)
                .collect::<Vec<_>>()
                .join("\n");
        }
    }
    fn watch(&self, cx: &mut Context<Self>) {
        cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor()
                    .timer(std::time::Duration::from_millis(550))
                    .await;
                if !this
                    .update(cx, |s, cx| {
                        while let Ok(e) = s.events.try_recv() {
                            if let Some(msg) = e.strip_prefix('!') {
                                s.stop = None;
                                s.elapsed = None;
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
                        if s.page == 3 {
                            s.read_log();
                        }
                        cx.notify();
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
    fn art(&self, path: Option<&PathBuf>, side: f32) -> Div {
        let frame = div()
            .size(px(side))
            .relative()
            .rounded_lg()
            .overflow_hidden()
            .flex_none();
        if let Some(p) = path {
            frame.child(img(p.clone()).size_full())
        } else {
            frame.child(
                img(self.banner.clone())
                    .absolute()
                    .left_0()
                    .top_0()
                    .h(px(side * 1.12))
                    .w(px(side * 2.)),
            )
        }
    }
    fn button(
        &self,
        label: impl Into<SharedString>,
        op: CommandUi,
        active: bool,
        cx: &mut Context<Self>,
    ) -> Stateful<Div> {
        use CommandUi::*;
        let label = label.into();
        let id = SharedString::from(match &op {
            Profile(i) => format!("profile{i}"),
            Install(i) => format!("install{i}"),
            Details(i) => format!("details{i}"),
            LaunchProfile(i) => format!("launch{i}"),
            Toggle(i) => format!("mod{i}"),
            Restore(p) | Add(p) => p.display().to_string(),
            _ => format!("{:?}-{label}", std::mem::discriminant(&op)),
        });
        let glyph = match op {
            Play => Some(if self.stop.is_some() { "stop" } else { "play" }),
            Folder => Some("folder-01"),
            Duplicate => Some("copy-01"),
            Pick(false) => Some("plus-sign"),
            Pick(true) => Some("folder-01"),
            Mode => Some("sliders-horizontal"),
            Backup => Some("download-04"),
            _ => None,
        };
        let hint = if label.is_empty() {
            match op {
                Mode => Some("Switch appearance"),
                Duplicate => Some("Duplicate profile"),
                Folder => Some("Open profile folder"),
                Pick(false) => Some("Import file"),
                Pick(true) => Some("Import folder"),
                _ => None,
            }
        } else {
            None
        };
        let play = matches!(op, Play);
        let base = div()
            .id(id)
            .flex()
            .flex_none()
            .items_center()
            .justify_center()
            .gap_2()
            .cursor_pointer()
            .text_sm()
            .font_weight(FontWeight::MEDIUM)
            .rounded(px(11.))
            .h(px(38.))
            .px_3()
            .border_1()
            .border_color(white(if active { 0.32 } else { 0.10 }))
            .bg(white(if active { 0.15 } else { 0.065 }))
            .text_color(white(0.91))
            .when(!play, |d| {
                d.hover(|s| s.bg(white(0.18)).border_color(white(0.32)))
            });
        let base = if play {
            let b = base
                .h(px(56.))
                .w(px(205.))
                .rounded(px(14.))
                .text_lg()
                .font_weight(FontWeight::SEMIBOLD);
            if self.lib.performance {
                b.bg(rgb(0x6043eb))
            } else {
                horizon::play(b).hover(|d| d.bg(rgb(0x7458ff)))
            }
        } else {
            base
        };
        base.when_some(hint, |d, text| {
            d.tooltip(move |_, cx| cx.new(|_| Hint(text.into())).into())
        })
        .when_some(glyph, |d, g| {
            d.child(icon(g, if play { 20. } else { 17. }, white(0.94)))
        })
        .when(!label.is_empty(), |d| d.child(label))
        .on_click(cx.listener(move |s, _, _, cx| {
            s.action(op.clone(), cx);
            cx.notify()
        }))
    }
}
fn caption(s: impl Into<SharedString>) -> Div {
    div()
        .text_xs()
        .font_weight(FontWeight::SEMIBOLD)
        .text_color(white(0.65))
        .child(s.into())
}
fn row(title: impl Into<SharedString>, detail: impl Into<SharedString>) -> Div {
    div()
        .flex()
        .items_center()
        .gap_3()
        .py_3()
        .border_b_1()
        .border_color(white(0.10))
        .child(
            div()
                .flex_1()
                .min_w_0()
                .child(
                    div()
                        .text_sm()
                        .font_weight(FontWeight::SEMIBOLD)
                        .truncate()
                        .child(title.into()),
                )
                .child(
                    div()
                        .mt_1()
                        .text_xs()
                        .text_color(white(0.64))
                        .truncate()
                        .child(detail.into()),
                ),
        )
}
impl Render for Home {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        use CommandUi::*;
        let l = &self.lib;
        let p = l.profile();
        let glass = !l.performance;
        let compact = window.viewport_size().width < px(850.);
        let narrow = window.viewport_size().width < px(600.);
        let active = p
            .mods
            .iter()
            .enumerate()
            .filter(|(i, _)| !p.disabled.contains(i))
            .count();
        let resources = l.assets.join("menu.scene").is_file();
        let engine = l.engines[p.light as usize].is_file();
        let runtime = if p.light { "Light" } else { "Nightly" };
        let look = horizon_theme::glass::Glass::default_look();
        glass::set_look(horizon::steady_plates(look, look.base));
        glass::begin_build(window);
        glass::set_plain(!glass, None);
        let height = f32::from(window.viewport_size().height);
        let mut rail = glass::plate(20.)
            .w(px(76.))
            .flex_none()
            .flex()
            .flex_col()
            .items_center()
            .p(px(10.))
            .gap_3()
            .child(
                self.button("", Pick(false), false, cx)
                    .w(px(54.))
                    .h(px(44.))
                    .border_color(rgb(0x6652bf)),
            );
        let mut list = div()
            .id("profiles")
            .flex_1()
            .w_full()
            .overflow_y_scroll()
            .flex()
            .flex_col()
            .gap_2();
        for (i, item) in l.profiles.iter().enumerate() {
            let selected = l.selected == i;
            let name = item.title.clone();
            list = list.child(
                div()
                    .id(("profile", i))
                    .tooltip(move |_, cx| cx.new(|_| Hint(name.clone())).into())
                    .flex_none()
                    .flex()
                    .justify_center()
                    .items_center()
                    .size(px(54.))
                    .rounded(px(13.))
                    .cursor_pointer()
                    .border_1()
                    .border_color(if selected {
                        Hsla::from(rgba(0xb4a6ffab))
                    } else {
                        white(0.08)
                    })
                    .bg(if selected {
                        Hsla::from(rgba(0x7151ff44))
                    } else {
                        white(0.04)
                    })
                    .hover(|d| d.bg(white(0.16)))
                    .child(self.art(item.artwork.as_ref(), 38.).when(
                        !item.mods.is_empty() && item.artwork.is_none(),
                        |d| {
                            d.child(
                                div()
                                    .absolute()
                                    .right_0()
                                    .bottom_0()
                                    .bg(rgb(0x6546cf))
                                    .rounded_sm()
                                    .px_1()
                                    .text_xs()
                                    .child(format!("{}", i + 1)),
                            )
                        },
                    ))
                    .on_click(cx.listener(move |s, _, _, cx| {
                        s.action(Profile(i), cx);
                        cx.notify()
                    })),
            );
        }
        rail = rail
            .child(list)
            .child(self.button("", Pick(true), false, cx))
            .child(self.button("", Mode, l.performance, cx))
            .child(caption("0.1.0"));
        let mut nav = glass::plate(15.).flex().items_center().h(px(46.)).px_1();
        let mut tabs = Vec::new();
        for (i, (name, glyph)) in [
            ("Home", "dashboard-square-01"),
            ("Mods", "puzzle"),
            ("Saves", "download-04"),
            ("Log", "computer-terminal-01"),
            ("Store", "package-01"),
            ("Library", "folder-01"),
        ]
        .into_iter()
        .enumerate()
        {
            let on = self.page == i;
            nav = nav.child(
                div()
                    .id(("top", i))
                    .relative()
                    .h_full()
                    .flex()
                    .items_center()
                    .px(px(if narrow {
                        4.
                    } else if compact {
                        8.
                    } else {
                        12.
                    }))
                    .text_color(white(if on { 1. } else { 0.66 }))
                    .font_weight(FontWeight::MEDIUM)
                    .cursor_pointer()
                    .hover(|d| d.text_color(white(1.)))
                    .child(name)
                    .when(on, |d| {
                        d.child(
                            div()
                                .absolute()
                                .bottom(px(4.))
                                .left(px(10.))
                                .right(px(10.))
                                .h(px(2.))
                                .rounded_full()
                                .bg(rgb(0x987fff)),
                        )
                    })
                    .on_click(cx.listener(move |s, _, w, cx| {
                        if i >= 4 {
                            s.focus.focus(w, cx);
                        }
                        s.action(Page(i), cx);
                        cx.notify()
                    })),
            );
            if i >= 4 {
                continue;
            }
            let title = if compact {
                name
            } else {
                ["Overview", "Installed mods", "Save files", "Session log"][i]
            };
            tabs.push(
                horizon::tab(format!("tab-{i}").into(), on)
                    .flex_1()
                    .min_w_0()
                    .text_sm()
                    .when(!compact, |d| {
                        d.child(icon(glyph, 16., white(if on { 1. } else { 0.72 })))
                    })
                    .child(title)
                    .when(i == 1 && active > 0, |d| {
                        d.child(caption(active.to_string()))
                    })
                    .when(!glass && on, |d| d.bg(rgb(0x493f6c)))
                    .on_click(cx.listener(move |s, _, w, cx| {
                        if i >= 4 {
                            s.focus.focus(w, cx);
                        }
                        s.action(Page(i), cx);
                        cx.notify()
                    })),
            );
        }
        let strip = div()
            .flex()
            .items_center()
            .w_full()
            .min_w_0()
            .gap(px(2.))
            .px(px(8.))
            .pt(px(8.))
            .pb(px(4.));
        let strip = if glass && self.page < 4 {
            horizon::pill_strip("home-tabs", self.page, 38., 8., strip, tabs)
        } else {
            strip.children(tabs)
        };
        let mut page = div().px_8().pb_6().flex().flex_col();
        match self.page {
            0 => {
                page = page
                    .child(
                        row(
                            "Engine",
                            if engine {
                                "Runtime located"
                            } else {
                                "Import the selected executable"
                            },
                        )
                        .child(self.button("Nightly", Runtime(false), !p.light, cx))
                        .child(self.button(
                            "Light",
                            Runtime(true),
                            p.light,
                            cx,
                        )),
                    )
                    .child(
                        row(
                            "Renderer",
                            if p.light {
                                "Fixed-function OpenGL"
                            } else {
                                "Use engine settings or override for this profile"
                            },
                        )
                        .when(!p.light, |d| {
                            d.child(self.button(
                                if p.vulkan { "Vulkan" } else { "Automatic" },
                                Renderer,
                                p.vulkan,
                                cx,
                            ))
                        }),
                    )
                    .child(
                        row(
                            "Game assets",
                            if resources {
                                l.assets.display().to_string()
                            } else {
                                "Drop an APK, ZIP or extracted resources folder here".into()
                            },
                        )
                        .child(self.button(
                            "Profile folder",
                            Folder,
                            false,
                            cx,
                        )),
                    )
                    .child(
                        row(
                            "New profile",
                            "Copy the current mod configuration with fresh engine saves",
                        )
                        .child(self.button(
                            "Duplicate",
                            Duplicate,
                            false,
                            cx,
                        )),
                    );
            }
            1 => {
                page = page.child(caption("ACTIVE PROFILE").mt_3());
                if p.mods.is_empty() {
                    page = page.child(row(
                        "Original Swordigo",
                        "No mods installed in this profile.",
                    ))
                }
                for (i, m) in p.mods.iter().enumerate() {
                    let enabled = !p.disabled.contains(&i);
                    page = page.child(
                        row(
                            m.file_name()
                                .unwrap_or_default()
                                .to_string_lossy()
                                .into_owned(),
                            format!("Load order {}", i + 1),
                        )
                        .child(self.button(
                            if enabled { "Enabled" } else { "Disabled" },
                            Toggle(i),
                            enabled,
                            cx,
                        )),
                    )
                }
                page = page.child(caption("AVAILABLE IN YOUR LIBRARY").mt_6());
                let mut seen = std::collections::HashSet::new();
                for m in l.profiles.iter().flat_map(|v| &v.mods) {
                    if !seen.insert(m.file_name())
                        || p.mods.iter().any(|v| v.file_name() == m.file_name())
                    {
                        continue;
                    }
                    page = page.child(
                        row(
                            m.file_name()
                                .unwrap_or_default()
                                .to_string_lossy()
                                .into_owned(),
                            "Combine with this selection in a new profile",
                        )
                        .child(self.button(
                            "Add to copy",
                            Add(m.clone()),
                            false,
                            cx,
                        )),
                    )
                }
                page = page.child(
                    row(
                        "Import a trusted mod",
                        "Native code runs with your permissions. Each import creates a profile.",
                    )
                    .child(self.button("Choose folder", Pick(true), false, cx)),
                );
            }
            2 => {
                page = page.child(
                    row("Save location", l.dir().join("saves").display().to_string())
                        .child(self.button("Open folder", Folder, false, cx))
                        .child(self.button("Back up", Backup, true, cx)),
                );
                let backups = l.backups();
                page = page.child(caption(format!("BACKUPS    /    {}", backups.len())).mt_6());
                for (i, b) in backups.iter().enumerate() {
                    let age = b
                        .metadata()
                        .and_then(|m| m.modified())
                        .ok()
                        .and_then(|t| t.elapsed().ok())
                        .map(|d| d.as_secs() / 60)
                        .unwrap_or(0);
                    page = page.child(
                        row(
                            format!("Snapshot {}   ·   {age} min ago", backups.len() - i),
                            "Restore into a separate profile, keeping current progress",
                        )
                        .child(self.button(
                            "Restore copy",
                            Restore(b.clone()),
                            false,
                            cx,
                        )),
                    )
                }
            }
            4 => {
                page=page.child(row("Discover mods",if self.busy{"Contacting store…".to_owned()}else{l.feed_status.clone()}).child(self.button("Refresh",Refresh,false,cx)))
.child(caption("Native mods run with your permissions. Check each source before installing.").mt_2());
                for (i, e) in l.catalog.iter().enumerate() {
                    if !format!(
                        "{} {} {} {} {}",
                        e.name,
                        e.id,
                        e.source(),
                        e.author,
                        e.description
                    )
                    .to_lowercase()
                    .contains(&self.query.to_lowercase())
                    {
                        continue;
                    }
                    let installed = l.profiles.iter().position(|p| {
                        p.mod_id == e.id && p.source == e.source() && p.version == e.version
                    });
                    let details = self.detail == Some(i);
                    let mut card = div()
                        .flex()
                        .items_center()
                        .gap_3()
                        .pt_4()
                        .child(self.art(e.art.as_ref(), 44.))
                        .child(
                            div()
                                .flex_1()
                                .min_w_0()
                                .child(
                                    div()
                                        .font_weight(FontWeight::SEMIBOLD)
                                        .child(e.name.clone()),
                                )
                                .child(caption(format!(
                                    "{}   ·   {}   {}",
                                    e.source(),
                                    e.version,
                                    e.author
                                ))),
                        );
                    card = card.child(self.button(
                        if details { "Close" } else { "Details" },
                        Details(i),
                        details,
                        cx,
                    ));
                    if let Some(idx) = installed {
                        card = card.child(self.button("Installed", Profile(idx), false, cx));
                    } else if details {
                        let update = l
                            .profiles
                            .iter()
                            .any(|p| p.source == e.source() && p.mod_id == e.id);
                        card = card.child(self.button(
                            if update { "Update copy" } else { "Install ZIP" },
                            Install(i),
                            true,
                            cx,
                        ));
                    }
                    page = page.child(card).child(
                        div()
                            .text_sm()
                            .mt_2()
                            .pb_3()
                            .border_b_1()
                            .border_color(white(0.12))
                            .text_color(white(0.8))
                            .child(if details && !e.long.is_empty() {
                                e.long.clone()
                            } else {
                                e.description.clone()
                            }),
                    );
                    if details {
                        if let Some(n) = e.downloads {
                            page = page.child(caption(format!("{n} downloads")).mt_2())
                        }
                        page = page.child(
                            caption(format!(
                                "{}   ·   {}",
                                e.id,
                                if e.official {
                                    "Checks signature, size, SHA-256 and manifest"
                                } else {
                                    "Unsigned community download"
                                }
                            ))
                            .mt_2(),
                        )
                    }
                }
            }
            5 => {
                page = page.child(
                    row(
                        "Your library",
                        format!(
                            "{} profiles   ·   Shared Swordigo resources",
                            l.profiles.len()
                        ),
                    )
                    .child(self.button("Import ZIP", Pick(false), false, cx)),
                );
                for (i, profile) in l.profiles.iter().enumerate() {
                    if !format!(
                        "{} {} {}",
                        profile.title, profile.mod_id, profile.description
                    )
                    .to_lowercase()
                    .contains(&self.query.to_lowercase())
                    {
                        continue;
                    }
                    let mut card = div()
                        .flex()
                        .items_center()
                        .gap_3()
                        .pt_4()
                        .child(self.art(profile.artwork.as_ref(), 48.))
                        .child(
                            div()
                                .flex_1()
                                .min_w_0()
                                .child(
                                    div()
                                        .text_lg()
                                        .font_weight(FontWeight::SEMIBOLD)
                                        .truncate()
                                        .child(profile.title.clone()),
                                )
                                .child(caption(format!(
                                    "{}   {}   ·   Profile {:02}",
                                    if profile.mods.is_empty() {
                                        "Original Swordigo"
                                    } else if profile.source.is_empty() {
                                        "Local"
                                    } else {
                                        &profile.source
                                    },
                                    profile.version,
                                    i + 1
                                ))),
                        );
                    card = card.child(self.button("Open", Profile(i), l.selected == i, cx));
                    if profile.blocked.is_none() {
                        card = card.child(self.button("Play", LaunchProfile(i), false, cx))
                    }
                    page = page.child(card);
                    if let Some(reason) = &profile.blocked {
                        page = page.child(caption(reason.clone()).text_color(rgb(0xffce92)))
                    }
                    page = page.child(
                        div()
                            .mt_2()
                            .pb_3()
                            .text_sm()
                            .text_color(white(0.79))
                            .border_b_1()
                            .border_color(white(0.1))
                            .child(if profile.mods.is_empty() {
                                "Play with no mods and an independent save location.".to_owned()
                            } else if profile.description.is_empty() {
                                profile
                                    .mods
                                    .iter()
                                    .filter_map(|m| m.file_name())
                                    .map(|n| n.to_string_lossy().into_owned())
                                    .collect::<Vec<_>>()
                                    .join(" · ")
                            } else {
                                profile.description.clone()
                            }),
                    );
                }
            }
            _ => {
                page = page
                    .child(
                        row(
                            "Session log",
                            l.dir().join("engine.log").display().to_string(),
                        )
                        .child(self.button("Refresh", Page(3), false, cx)),
                    )
                    .child(
                        div()
                            .text_xs()
                            .font_family("monospace")
                            .mt_3()
                            .text_color(rgb(0xabc7dc))
                            .child(if self.log.is_empty() {
                                "No engine output yet.".into()
                            } else {
                                self.log.clone()
                            }),
                    )
            }
        }
        let header = div()
            .flex()
            .items_center()
            .gap_3()
            .flex_none()
            .h(px(48.))
            .child(
                glass::plate(14.)
                    .id("waygate-home")
                    .cursor_pointer()
                    .on_click(cx.listener(|s, _, _, cx| {
                        s.page = 0;
                        cx.notify()
                    }))
                    .w(px(76.))
                    .h(px(40.))
                    .flex()
                    .items_center()
                    .justify_center()
                    .child(icon("game-controller-01", 22., white(0.9))),
            )
            .child(nav)
            .when(self.page >= 4 && !compact, |d| {
                d.child(
                    div()
                        .id("search")
                        .flex()
                        .gap_2()
                        .items_center()
                        .rounded_lg()
                        .border_1()
                        .border_color(white(0.14))
                        .bg(white(0.08))
                        .px_3()
                        .h(px(38.))
                        .max_w(px(184.))
                        .cursor_text()
                        .child(icon("search-01", 16., white(0.65)))
                        .child(div().truncate().text_sm().child(if self.query.is_empty() {
                            "Type to search".into()
                        } else {
                            self.query.clone()
                        }))
                        .on_click(cx.listener(|s, _, w, cx| {
                            s.focus.focus(w, cx);
                            cx.notify()
                        })),
                )
            })
            .child(div().flex_1())
            .when(
                self.page < 4 && window.viewport_size().width > px(1000.),
                |d| {
                    d.child(self.button("Import file", Pick(false), false, cx))
                        .child(self.button("Import folder", Pick(true), false, cx))
                },
            )
            .when(!narrow, |d| {
                d.child(self.button(if glass { "Glass" } else { "Performance" }, Mode, false, cx))
            });
        let mut hero = div()
            .flex()
            .flex_col()
            .justify_center()
            .flex_none()
            .h(px(
                (height * 0.655 - 74.).clamp(222., height.max(500.) - 280.)
            ))
            .gap_3()
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap_4()
                    .child(self.art(p.artwork.as_ref(), 56.))
                    .child(
                        div()
                            .font_family(horizon_theme::glass::DISPLAY_FONT)
                            .text_size(px(if compact { 28. } else { 42. }))
                            .line_height(px(58.))
                            .font_weight(FontWeight::SEMIBOLD)
                            .truncate()
                            .child(p.title.clone()),
                    ),
            )
            .child(
                div().flex().child(
                    div()
                        .rounded_lg()
                        .bg(gpui::black().opacity(0.27))
                        .px_3()
                        .py_1()
                        .text_sm()
                        .text_color(white(0.84))
                        .child(format!(
                            "Profile {:02}   ·   {}   ·   {runtime}   ·   {}",
                            l.selected + 1,
                            if active == 0 {
                                "Vanilla".to_owned()
                            } else {
                                format!("{active} mod{}", if active == 1 { "" } else { "s" })
                            },
                            if resources {
                                "Assets linked"
                            } else {
                                "Import assets"
                            }
                        )),
                ),
            )
            .child(
                div()
                    .mt_4()
                    .flex()
                    .gap(px(10.))
                    .items_center()
                    .when(p.blocked.is_none() || active == 0, |d| {
                        d.child(self.button(
                            if self.stop.is_some() {
                                "Stop game"
                            } else {
                                "Play"
                            },
                            Play,
                            true,
                            cx,
                        ))
                    })
                    .when(p.blocked.is_some() && active > 0, |d| {
                        d.child(self.button("Desktop port required", Page(5), false, cx))
                    })
                    .child(
                        self.button("", Folder, false, cx)
                            .size(px(56.))
                            .rounded(px(14.)),
                    )
                    .child(
                        self.button("", Duplicate, false, cx)
                            .size(px(56.))
                            .rounded(px(14.)),
                    ),
            );
        if let Some(t) = self.elapsed {
            let secs = t.elapsed().as_secs();
            hero = hero.child(caption(format!(
                "Session   {:02}:{:02}",
                secs / 60,
                secs % 60
            )))
        }
        let panel = glass::plate(20.)
            .flex_1()
            .min_h_0()
            .flex()
            .flex_col()
            .when(self.page < 4, |d| d.child(strip))
            .child(
                div()
                    .id(("content", self.page))
                    .flex_1()
                    .overflow_y_scroll()
                    .child(page),
            )
            .child(
                div()
                    .flex()
                    .gap_2()
                    .items_center()
                    .px_6()
                    .py_3()
                    .border_t_1()
                    .border_color(white(0.08))
                    .child(
                        div()
                            .size(px(7.))
                            .rounded_full()
                            .bg(rgb(if self.stop.is_some() {
                                0x4ade80
                            } else {
                                0xad99ff
                            })),
                    )
                    .child(
                        div()
                            .text_sm()
                            .text_color(white(0.76))
                            .child(self.message.clone()),
                    ),
            );
        div()
            .id("home")
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|s, e: &KeyDownEvent, _, cx| {
                if s.page < 4 {
                    return;
                }
                match e.keystroke.key.as_str() {
                    "escape" => s.query.clear(),
                    "backspace" => {
                        s.query.pop();
                    }
                    "space" => s.query.push(' '),
                    k if k.chars().count() == 1 && s.query.len() < 72 => s.query.push_str(k),
                    _ => return,
                }
                cx.notify()
            }))
            .relative()
            .size_full()
            .bg(rgb(0x0a0919))
            .text_color(white(1.))
            .font_family(horizon_theme::FONT)
            .when(glass, |d| {
                d.child(
                    div()
                        .absolute()
                        .inset_0()
                        .size_full()
                        .child(self.scene.clone()),
                )
                .on_mouse_move(cx.listener(|s, e: &MouseMoveEvent, w, cx| {
                    s.scene.update(cx, |scene, cx| {
                        scene.point(e.position, w.viewport_size(), cx)
                    })
                }))
            })
            .on_drop(
                cx.listener(|s, paths: &ExternalPaths, _, cx| s.import(paths.paths().to_vec(), cx)),
            )
            .child(
                div()
                    .relative()
                    .size_full()
                    .flex()
                    .flex_col()
                    .p(px(14.))
                    .gap(px(12.))
                    .child(header)
                    .child(
                        div()
                            .flex()
                            .flex_1()
                            .min_h_0()
                            .gap(px(if compact { 12. } else { 30. }))
                            .child(rail)
                            .child(
                                div()
                                    .flex_1()
                                    .min_w_0()
                                    .flex()
                                    .flex_col()
                                    .when(!compact, |d| d.pr_4())
                                    .when(self.page < 4, |d| d.child(hero))
                                    .child(panel),
                            ),
                    ),
            )
    }
}
pub fn run(lib: Library) {
    gpui_platform::application()
        .with_assets(horizon::Assets)
        .run(move |cx| {
            use horizon_theme::fonts::*;
            cx.text_system()
                .add_fonts(
                    [
                        GEIST_REGULAR,
                        GEIST_MEDIUM,
                        GEIST_SEMIBOLD,
                        BRICOLAGE_DISPLAY_SEMIBOLD,
                        BRICOLAGE_HEADING_SEMIBOLD,
                    ]
                    .into_iter()
                    .map(std::borrow::Cow::Borrowed)
                    .collect(),
                )
                .unwrap();
            cx.on_window_closed(|cx, _| {
                if cx.windows().is_empty() {
                    cx.quit()
                }
            })
            .detach();
            let bounds = Bounds::centered(None, size(px(1060.), px(680.)), cx);
            if let Err(err) = cx.open_window(
                WindowOptions {
                    window_bounds: Some(WindowBounds::Windowed(bounds)),
                    titlebar: Some(TitlebarOptions {
                        title: Some("Caver Waygate".into()),
                        ..Default::default()
                    }),
                    window_min_size: Some(size(px(520.), px(610.))),
                    ..Default::default()
                },
                move |_, cx| {
                    cx.new(move |cx| {
                        let (sender, events) = channel();
                        Home {
                            detail: None,
                            query: String::new(),
                            focus: cx.focus_handle(),
                            scene: cx.new(|_| Scene::new()),
                            banner: Arc::new(Image::from_bytes(
                                ImageFormat::Webp,
                                include_bytes!("../assets/relaunch_skyline.webp").to_vec(),
                            )),
                            page: 0,
                            log: String::new(),
                            elapsed: None,
                            lib,
                            events,
                            sender,
                            stop: None,
                            message: "Drop an APK, ZIP or trusted mod folder to import".into(),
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
