// SPDX-License-Identifier: GPL-3.0-only

use gpui::{prelude::*, *};
use horizon_launcher_scenery::{Backdrop, glass};
use std::{
    sync::Arc,
    time::{Duration, Instant},
};

const ART: &[u8] = include_bytes!("../assets/waygate-dusk.webp");

pub struct Dusk {
    image: Arc<Image>,
    clock: Instant,
    running: bool,
    still_at: f32,
    scheduled: bool,
}

impl Dusk {
    pub fn new() -> Self {
        Self {
            image: Arc::new(Image::from_bytes(ImageFormat::Webp, ART.to_vec())),
            clock: Instant::now(),
            running: false,
            still_at: 0.,
            scheduled: false,
        }
    }

    /// Downsample and blur the exact artwork used in the viewport, not a separate sky.
    pub fn frost(size: Size<Pixels>) {
        const PITCH: f64 = 5.;
        let width = (f64::from(f32::from(size.width)) / PITCH).ceil() as u32;
        let height = (f64::from(f32::from(size.height)) / PITCH).ceil() as u32;
        if width == 0 || height == 0 {
            return;
        }
        let art = image::load_from_memory(ART).expect("bundled Waygate dusk");
        let texels: Vec<_> = art
            .resize_exact(width, height, image::imageops::FilterType::Triangle)
            .to_rgb8()
            .pixels()
            .map(|p| p.0.map(|v| f64::from(v) / 255.))
            .collect();
        glass::put_backdrop(Backdrop::from_texels(
            &texels,
            width as usize,
            height as usize,
            PITCH,
            19.,
        ));
    }
}

impl Render for Dusk {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let now = Instant::now();
        let active = self.running && window.is_window_active() && !cx.reduce_motion();
        let t = self.still_at
            + if active {
                now.duration_since(self.clock).as_secs_f32()
            } else {
                0.
            };
        // Tick just the scenery layer. No layout or frosted-panel rebake per frame.
        if active && !self.scheduled {
            self.scheduled = true;
            cx.spawn(async move |this, cx| {
                cx.background_executor()
                    .timer(Duration::from_millis(42))
                    .await;
                let _ = this.update(cx, |s, cx| {
                    s.scheduled = false;
                    cx.notify();
                });
            })
            .detach();
        }
        div()
            .absolute()
            .inset_0()
            .overflow_hidden()
            .child(
                img(self.image.clone())
                    .size_full()
                    .object_fit(ObjectFit::Fill),
            )
            .child(
                canvas(
                    |_, _, _| (),
                    move |b, (), window, _| {
                        let w = f32::from(b.size.width);
                        let h = f32::from(b.size.height);
                        // Sparks originate by the sword and cool as they rise into the valley.
                        for i in 0..22 {
                            let phase = (i as f32 * 0.618_034
                                + t * (0.105 + (i % 5) as f32 * 0.009))
                                .fract();
                            let sway = (phase * 6.3 + i as f32 * 2.31).sin();
                            let x = 0.76 - phase * (0.12 + (i % 6) as f32 * 0.027) + sway * 0.055;
                            let y = 0.64 - phase * (0.28 + (i % 4) as f32 * 0.047);
                            let fade =
                                (phase * std::f32::consts::PI).sin().powi(2) * (1. - phase * 0.6);
                            let center = b.origin + point(px(x * w), px(y * h));
                            let dim = if i % 5 == 0 { 3. } else { 2. };
                            let rgb = Hsla::from(rgb(if i % 3 == 0 { 0xffd095 } else { 0xff9b57 }));
                            window.paint_quad(fill(
                                Bounds::new(center, size(px(dim), px(dim))),
                                rgb.opacity(fade * 0.68),
                            ));
                        }
                        // Cool fireflies sit deeper in the valley, distinct from the warm sword sparks.
                        for i in 0..9 {
                            let seed = i as f32 * 1.71;
                            let x = 0.35 + i as f32 * 0.048 + (t * 0.57 + seed).sin() * 0.025;
                            let y = 0.57 + seed.sin() * 0.12 + (t * 0.34 + seed).cos() * 0.034;
                            let fade = 0.12 + 0.19 * (t * 0.79 + seed).sin().powi(2);
                            window.paint_quad(fill(
                                Bounds::new(
                                    b.origin + point(px(x * w), px(y * h)),
                                    size(px(2.), px(2.)),
                                ),
                                Hsla::from(rgb(0x9bdcd9)).opacity(fade),
                            ));
                        }
                    },
                )
                .absolute()
                .inset_0(),
            )
    }
}

impl Dusk {
    pub fn set_motion(&mut self, enabled: bool) {
        if self.running != enabled {
            self.still_at = if enabled {
                self.still_at
            } else {
                self.still_at + self.clock.elapsed().as_secs_f32()
            };
            self.running = enabled;
            self.clock = Instant::now();
        }
    }
}
