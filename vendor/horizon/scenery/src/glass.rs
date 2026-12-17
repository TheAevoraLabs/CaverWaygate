//! Horizon glass plates for Waygate, using the launcher artwork as the backdrop.

use crate::Backdrop;
use gpui::{
    canvas, div, prelude::*, px, rgb, AnyElement, Bounds, Corners, Div, Pixels, RenderImage, Window,
};
use horizon_theme::glass::Glass;
use std::{cell::RefCell, sync::Arc};

const PIECE: f32 = 4.;

struct Plates {
    backdrop: Option<Backdrop>,
    look: Glass,
    plain: bool,
    edge: Option<u32>,
    // Layout/backdrop changes invalidate the cached full viewport image.
    full: Option<(f32, f32, Arc<RenderImage>)>,
    retired: Vec<Arc<RenderImage>>,
}

impl Plates {
    fn invalidate(&mut self) {
        if let Some((_, _, image)) = self.full.take() {
            self.retired.push(image);
        }
    }
}

thread_local! {
    static PLATES: RefCell<Plates> = RefCell::new(Plates {
        backdrop: None,
        look: Glass::default_look(),
        plain: false,
        edge: None,
        full: None,
        retired: Vec::new(),
    });
}

pub fn set_plain(plain: bool, edge: Option<u32>) {
    PLATES.with_borrow_mut(|p| {
        if p.plain != plain || p.edge != edge {
            p.plain = plain;
            p.edge = edge;
            p.invalidate();
        }
    });
}

pub fn set_look(look: Glass) {
    PLATES.with_borrow_mut(|p| {
        if p.look != look {
            p.look = look;
            p.invalidate();
        }
    });
}

pub fn put_backdrop(backdrop: Backdrop) {
    PLATES.with_borrow_mut(|p| {
        p.backdrop = Some(backdrop);
        p.invalidate();
    });
}

pub fn begin_build(window: &mut Window) {
    let retired = PLATES.with_borrow_mut(|p| std::mem::take(&mut p.retired));
    for image in retired {
        let _ = window.drop_image(image);
    }
}

fn backdrop(radius: f32) -> AnyElement {
    let plain = PLATES.with_borrow(|p| p.plain.then(|| rgb(p.look.plate)));
    if let Some(colour) = plain {
        return div()
            .absolute()
            .top_0()
            .left_0()
            .size_full()
            .rounded(px(radius))
            .bg(colour)
            .into_any_element();
    }
    canvas(
        |_, _, _| {},
        move |bounds, (), window, _| paint(bounds, Corners::all(px(radius)), window),
    )
    .absolute()
    .top_0()
    .left_0()
    .size_full()
    .into_any_element()
}

pub fn plate(radius: f32) -> Div {
    let edge = PLATES.with_borrow(|p| match p.edge {
        Some(edge) => rgb(edge).into(),
        None => gpui::white().opacity(0.09),
    });
    div()
        .relative()
        .rounded(px(radius))
        .border_1()
        .border_color(edge)
        .child(backdrop(radius))
}

fn build_dark_full_image(backdrop: &Backdrop, look: &Glass, vw: f32, vh: f32) -> Arc<RenderImage> {
    let (cols, rows) = texels(vw, vh);
    let tint = [16, 8, 0].map(|s| ((look.plate >> s) & 255) as f32 / 255.);
    let a = look.plate_alpha;

    let mut buf = image::RgbaImage::new(cols + 2, rows + 2);
    for (row, line) in buf.rows_mut().enumerate() {
        let y = (row as f32 - 0.5) * vh / rows as f32;
        for (col, p) in line.enumerate() {
            let x = (col as f32 - 0.5) * vw / cols as f32;
            let c = backdrop.at(x as f64, y as f64);
            let mixed = [0, 1, 2].map(|i| ((tint[i] * a + c[i] * (1. - a)) * 255.).round() as u8);
            // BGRA, opaque.
            *p = image::Rgba([mixed[2], mixed[1], mixed[0], 255]);
        }
    }

    Arc::new(RenderImage::new([image::Frame::new(buf)]))
}

fn paint(bounds: Bounds<Pixels>, corners: Corners<Pixels>, window: &mut Window) {
    let viewport = window.viewport_size();
    let (vw, vh) = (f32::from(viewport.width), f32::from(viewport.height));
    if vw <= 0. || vh <= 0. {
        return;
    }
    let (cols, rows) = texels(vw, vh);
    let (tx, ty) = (vw / cols as f32, vh / rows as f32);
    let outer = Bounds::new(
        gpui::point(-px(tx), -px(ty)),
        viewport + gpui::size(px(tx * 2.), px(ty * 2.)),
    );

    let image = PLATES.with_borrow_mut(|p| {
        if !p
            .full
            .as_ref()
            .is_some_and(|(w, h, _)| (*w, *h) == (vw, vh))
        {
            p.invalidate();
            let backdrop = p.backdrop.as_ref()?;
            p.full = Some((vw, vh, build_dark_full_image(backdrop, &p.look, vw, vh)));
        }
        p.full.as_ref().map(|(_, _, image)| Arc::clone(image))
    });
    if let Some(image) = image {
        let _ = window.paint_image(bounds, outer, corners, image, 0, false);
    }
}

fn texels(w: f32, h: f32) -> (u32, u32) {
    (
        (w / PIECE).ceil().max(1.) as u32,
        (h / PIECE).ceil().max(1.) as u32,
    )
}
