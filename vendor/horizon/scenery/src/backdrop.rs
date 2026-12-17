//! Backdrop sampling retained from Horizon's glass renderer (LGPL-3.0-or-later).

pub struct Backdrop {
    pub w: usize,
    pub h: usize,
    /// Logical pixels per texel.
    pub px: f64,
    /// The blurred scene before saturation: one colour per texel.
    glass: Vec<[f32; 3]>,
    /// No blur: texels are read as squares, since filtering between them would soften the pixel
    /// art the blur setting is meant to leave sharp (#12062).
    sharp: bool,
}

impl Backdrop {
    /// The backdrop of any picture: `base` is `w` × `h` colours (0 to 1), `px` logical pixels
    /// each, blurred by `blur` px.
    pub fn from_texels(base: &[[f64; 3]], w: usize, h: usize, px: f64, blur: f64) -> Backdrop {
        let glass = box_blur_rgb(base, w, h, blur / px)
            .into_iter()
            .map(|c| c.map(|v| v as f32))
            .collect();
        Backdrop {
            w,
            h,
            px,
            glass,
            sharp: blur <= 0.,
        }
    }

    /// The blurred colour at a point in logical pixels (bilinear between texel centres, or the
    /// texel under it with no blur), then saturated.
    pub fn at(&self, x: f64, y: f64) -> [f32; 3] {
        let grid = &self.glass;
        if self.sharp {
            let x = clamp((x / self.px).floor(), 0., (self.w - 1) as f64) as usize;
            let y = clamp((y / self.px).floor(), 0., (self.h - 1) as f64) as usize;
            return Self::finish(grid[y * self.w + x]);
        }
        let fx = clamp(x / self.px - 0.5, 0., (self.w - 1) as f64);
        let fy = clamp(y / self.px - 0.5, 0., (self.h - 1) as f64);
        let (x0, y0) = (fx.floor() as usize, fy.floor() as usize);
        let (x1, y1) = ((x0 + 1).min(self.w - 1), (y0 + 1).min(self.h - 1));
        let (tx, ty) = ((fx - x0 as f64) as f32, (fy - y0 as f64) as f32);
        let px = |x: usize, y: usize| grid[y * self.w + x];
        let l = |a: [f32; 3], b: [f32; 3], t: f32| [0, 1, 2].map(|i| a[i] + (b[i] - a[i]) * t);
        let blurred = l(
            l(px(x0, y0), px(x1, y0), tx),
            l(px(x0, y1), px(x1, y1), tx),
            ty,
        );
        Self::finish(blurred)
    }

    fn finish(blurred: [f32; 3]) -> [f32; 3] {
        saturate(blurred.map(f64::from), 1.4).map(|v| clamp(v, 0., 1.) as f32)
    }
}

fn box_blur_rgb(src: &[[f64; 3]], w: usize, h: usize, sigma: f64) -> Vec<[f64; 3]> {
    if sigma <= 0. {
        return src.to_vec();
    }
    let mut a = src.to_vec();
    let mut b = vec![[0.; 3]; w * h];
    for r in box_radii(sigma) {
        box_pass(&a, &mut b, w, h, r, true);
        box_pass(&b, &mut a, w, h, r, false);
    }
    a
}

/// The radii of three boxes (a box of radius `r` is `2r + 1` wide) whose variances add up to
/// `sigma`'s: Kutskir's "boxes for gauss".
fn box_radii(sigma: f64) -> [usize; 3] {
    let n = 3.;
    let ideal = (12. * sigma * sigma / n + 1.).sqrt();
    let mut lower = ideal.floor() as i64;
    if lower % 2 == 0 {
        lower -= 1;
    }
    let lower = lower.max(1);
    let upper = lower + 2;
    let l = lower as f64;
    // How many of the three take the lower width.
    let m = ((12. * sigma * sigma - n * l * l - 4. * n * l - 3. * n) / (-4. * l - 4.)).round();
    std::array::from_fn(|i| {
        let width = if (i as f64) < m { lower } else { upper };
        ((width - 1) / 2) as usize
    })
}

/// One box blur of radius `r` along the rows (`horizontal`) or the columns, edges held.
fn box_pass(
    src: &[[f64; 3]],
    out: &mut [[f64; 3]],
    w: usize,
    h: usize,
    r: usize,
    horizontal: bool,
) {
    let (lines, len, stride, step) = if horizontal {
        (h, w, w, 1)
    } else {
        (w, h, 1, w)
    };
    let r = r as i64;
    let scale = 1. / (2 * r + 1) as f64;
    for line in 0..lines {
        let base = line * stride;
        let at = |i: i64| src[base + i.clamp(0, len as i64 - 1) as usize * step];
        let mut sum = [0.; 3];
        for k in -r..=r {
            let c = at(k);
            for ch in 0..3 {
                sum[ch] += c[ch];
            }
        }
        for i in 0..len as i64 {
            out[base + i as usize * step] = sum.map(|v| v * scale);
            let (add, sub) = (at(i + 1 + r), at(i - r));
            for ch in 0..3 {
                sum[ch] += add[ch] - sub[ch];
            }
        }
    }
}

/// CSS `saturate(s)` (Filter Effects' matrix).
fn saturate([r, g, b]: [f64; 3], s: f64) -> [f64; 3] {
    [
        (0.213 + 0.787 * s) * r + (0.715 - 0.715 * s) * g + (0.072 - 0.072 * s) * b,
        (0.213 - 0.213 * s) * r + (0.715 + 0.285 * s) * g + (0.072 - 0.072 * s) * b,
        (0.213 - 0.213 * s) * r + (0.715 - 0.715 * s) * g + (0.072 + 0.928 * s) * b,
    ]
}

fn clamp(v: f64, lo: f64, hi: f64) -> f64 {
    v.max(lo).min(hi)
}
