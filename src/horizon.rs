// SPDX-License-Identifier: LGPL-3.0-or-later
// Adapted from Horizon launcher glass_ui.rs, glass_home.rs, glass_home_tabs.rs,
// motion.rs and blocks.rs on 2026-12-17. Waygate supplies actions and appearance.
use gpui::{prelude::*, *};
use horizon_theme::glass::{Glass, ink, radius};
use std::{
    borrow::Cow,
    cell::{Cell, RefCell},
    collections::HashMap,
    rc::Rc,
};

pub struct Assets;
impl gpui::AssetSource for Assets {
    fn load(&self, path: &str) -> gpui::Result<Option<Cow<'static, [u8]>>> {
        if let Some(name) = path
            .strip_prefix("icons/glass/")
            .and_then(|p| p.strip_suffix(".svg"))
        {
            return Ok(horizon_theme::glass_icons::get(name).map(Cow::Borrowed));
        }
        let name = path
            .strip_prefix("icons/")
            .and_then(|p| p.strip_suffix(".svg"));
        Ok(name.and_then(horizon_theme::icons::get).map(Cow::Borrowed))
    }

    fn list(&self, _path: &str) -> gpui::Result<Vec<SharedString>> {
        Ok(horizon_theme::icons::ALL
            .iter()
            .map(|(name, _)| format!("icons/{name}.svg").into())
            .chain(
                horizon_theme::glass_icons::ALL
                    .iter()
                    .map(|(name, _)| format!("icons/glass/{name}.svg").into()),
            )
            .collect())
    }
}
pub fn icon(name: &'static str, size: f32, color: Hsla) -> Svg {
    svg()
        .path(format!("icons/glass/{name}.svg"))
        .flex_none()
        .size(px(size))
        .text_color(color)
}

pub fn white(a: f32) -> Hsla {
    gpui::white().opacity(a)
}
fn grad(angle: f32, from: Hsla, to: Hsla) -> Background {
    linear_gradient(
        angle,
        linear_color_stop(from, 0.),
        linear_color_stop(to, 1.),
    )
}
fn color(c: u32) -> Hsla {
    rgb(c).into()
}
fn eased(motion: horizon_theme::Motion) -> Animation {
    Animation::new(motion.duration()).with_easing(move |t| motion.ease(t))
}
/// A pill's resting place (left, width) and the slide it plays: when it began, and from where.
type PillState = ((f32, f32), Option<(std::time::Instant, (f32, f32))>);

thread_local! {
    /// Where each segmented control's options were last drawn, and its pill: the option's place
    /// and width from the control's left edge; where the pill rests, and the slide it is playing
    /// (when it started, and where it came from) while one runs.
    static SEG_BOUNDS: RefCell<HashMap<String, Vec<(f32, f32)>>> = RefCell::new(HashMap::new());
    static SEG_PILL: RefCell<HashMap<String, PillState>> = RefCell::new(HashMap::new());
}

/// The pill's slide between a segmented control's options (the site's, a hair short of the
/// card spring).
const SEG_SLIDE: horizon_theme::Motion = horizon_theme::Motion {
    name: "seg-slide",
    ms: 280,
    curve: [0.22, 0.9, 0.3, 1.12],
};

/// Where a row of options with a sliding pill starts: its options' places are kept from it.
pub type PillOrigin = Rc<Cell<Option<gpui::Point<Pixels>>>>;

/// Records the row's origin (an absolute layer filling the row).
pub fn pill_origin(origin: &PillOrigin) -> impl IntoElement {
    let origin = origin.clone();
    canvas(
        move |bounds, _, _| origin.set(Some(bounds.origin)),
        |_, _, _, _| {},
    )
    .absolute()
    .top_0()
    .left_0()
    .size_full()
}

/// Records option `i`'s place and width in row `id` (an absolute layer filling the option).
pub fn pill_probe(id: impl Into<String>, i: usize, origin: PillOrigin) -> impl IntoElement {
    let key = id.into();
    canvas(
        move |bounds, _, _| {
            if let Some(o) = origin.get() {
                let left = f32::from(bounds.origin.x - o.x);
                let width = f32::from(bounds.size.width);
                SEG_BOUNDS.with_borrow_mut(|all| {
                    let row = all.entry(key.clone()).or_default();
                    if row.len() <= i {
                        row.resize(i + 1, (0., 0.));
                    }
                    row[i] = (left, width);
                });
            }
        },
        |_, _, _, _| {},
    )
    .absolute()
    .top_0()
    .left_0()
    .size_full()
}

/// The pill of row `id`, drawn by `base` (absolute, its height set) at option `active`'s
/// recorded place, sliding there on [`SEG_SLIDE`] when it changes. None until the row has been
/// drawn once.
pub fn sliding_pill(id: &str, active: usize, base: impl Fn() -> Div) -> Option<AnyElement> {
    let at = SEG_BOUNDS.with_borrow(|all| {
        all.get(id)
            .and_then(|row| row.get(active).copied())
            .filter(|&(_, w)| w > 0.)
    })?;
    // A new place starts a slide; while one runs the pill keeps being built on its animation
    // (a rebuild that drops it would snap it to the end), and once it is done the pill rests.
    // As `motion::knob` does for a switch.
    let running = SEG_PILL.with_borrow_mut(|pills| {
        let entry = pills.entry(id.to_string()).or_insert((at, None));
        if entry.0 != at {
            entry.1 = Some((std::time::Instant::now(), entry.0));
            entry.0 = at;
        }
        match entry.1 {
            Some((since, from)) if since.elapsed() < SEG_SLIDE.duration() => Some((since, from)),
            _ => {
                entry.1 = None;
                None
            }
        }
    });
    Some(match running {
        None => base().left(px(at.0)).w(px(at.1)).into_any_element(),
        Some((since, from)) => {
            static START: std::sync::OnceLock<std::time::Instant> = std::sync::OnceLock::new();
            let start = *START.get_or_init(std::time::Instant::now);
            let key = ElementId::named_usize(
                format!("{id}-pill"),
                since.saturating_duration_since(start).as_micros() as usize,
            );
            base()
                .with_animation(key, eased(SEG_SLIDE), move |d, p| {
                    d.left(px(from.0 + (at.0 - from.0) * p))
                        .w(px(from.1 + (at.1 - from.1) * p))
                })
                .into_any_element()
        }
    })
}

pub fn tab(id: SharedString, on: bool) -> Stateful<Div> {
    div()
        .id(id.clone())
        .relative()
        .flex()
        .items_center()
        .justify_center()
        .gap(px(7.))
        .h(px(38.))
        .px(px(12.))
        .rounded(px(radius::CONTROL))
        .cursor_pointer()
        .font_family(horizon_theme::glass::FONT)
        .font_weight(FontWeight::MEDIUM)
        .text_color(white(if on { ink::FULL } else { ink::BODY }))
        .hover(|d| d.text_color(white(1.)))
}
pub fn pill_strip(
    id: &'static str,
    active: usize,
    h: f32,
    top: f32,
    row: Div,
    tabs: impl IntoIterator<Item = Stateful<Div>>,
) -> Div {
    let origin = PillOrigin::default();
    let row = row.relative().child(pill_origin(&origin)).children(
        tabs.into_iter()
            .enumerate()
            .map(|(i, tab)| tab.child(pill_probe(id, i, origin.clone()))),
    );
    let accent = Glass::default_look().accent;
    let pill = sliding_pill(id, active, move || {
        div()
            .absolute()
            .top(px(top))
            .h(px(h))
            .rounded(px(radius::CONTROL))
            .bg(grad(180., white(0.16), white(0.07)))
            .border_1()
            .border_color(white(0.30))
            .shadow(vec![
                gpui::BoxShadow {
                    color: gpui::white().opacity(0.18),
                    offset: gpui::point(px(0.), px(1.)),
                    blur_radius: px(0.),
                    spread_radius: px(0.),
                    inset: true,
                },
                gpui::BoxShadow {
                    color: color(accent).opacity(0.45),
                    offset: gpui::point(px(0.), px(6.)),
                    blur_radius: px(18.),
                    spread_radius: px(-8.),
                    inset: false,
                },
            ])
    });
    // The pill first, so the names are drawn over it.
    div().relative().children(pill).child(row)
}
pub fn play(base: Stateful<Div>) -> Stateful<Div> {
    let look = Glass::default_look();
    let accent = color(look.accent);
    let on_accent = color(look.on_accent);
    // The gradient's far end leans away from the label's ink (deeper under white
    // ink, lighter under dark ink), so the label and the menu dots on that end
    // keep their contrast across the whole button.
    let (accent_hex, ink) = (look.accent, look.on_accent);
    let far = if horizon_theme::contrast(ink, 0x000000) > horizon_theme::contrast(ink, 0xffffff) {
        horizon_theme::glass::mix_oklab(accent_hex, 0x000000, 0.75)
    } else {
        horizon_theme::glass::mix_oklab(look.accent, 0xffffff, 0.25)
    };
    base.bg(grad(135., accent, color(far)))
        .border_color(white(0.16))
        .shadow(vec![
            // The site's primary: a light line along the top edge, a glow under it.
            gpui::BoxShadow {
                color: white(0.22),
                offset: gpui::point(px(0.), px(1.)),
                blur_radius: px(0.),
                spread_radius: px(0.),
                inset: true,
            },
            gpui::BoxShadow {
                color: accent.opacity(0.7),
                offset: gpui::point(px(0.), px(6.)),
                blur_radius: px(22.),
                spread_radius: px(-8.),
                inset: false,
            },
        ])
        .text_color(on_accent)
}
/// How much of the accent's dark base a content plate takes over the sunset. The mockup's 22 %
/// let the bright sun shine through settings, dialogs and lists; at 85 % text sits on a steady
/// surface and the scene stays decoration around it. Glass (the white tint) still lightens it.
const STEADY_BASE: f32 = 0.85;

/// The look's plates mixed as `Glass::new` does, from `base` at [`STEADY_BASE`] instead of the
/// mockup's.
pub fn steady_plates(mut look: Glass, base: u32) -> Glass {
    let tint = look.tint;
    let alpha = tint + (1. - tint) * STEADY_BASE;
    look.plate = [16u32, 8, 0].iter().fold(0, |out, s| {
        let base = ((base >> s) & 255) as f32 / 255.;
        let premul = tint + (1. - tint) * STEADY_BASE * base;
        out | (((premul / alpha) * 255.).round().clamp(0., 255.) as u32) << s
    });
    look.plate_alpha = alpha;
    look
}
