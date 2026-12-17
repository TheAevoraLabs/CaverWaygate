// SPDX-License-Identifier: LGPL-3.0-or-later
// Adapted from Horizon launcher glass_ui.rs, glass_home.rs, glass_home_tabs.rs,
// motion.rs and blocks.rs on 2026-12-17. Waygate supplies actions and appearance.
use gpui::{prelude::*, *};
use horizon_theme::glass::Glass;
use std::borrow::Cow;

// Only the launcher’s actual button and navigation icons are exposed to GPUI.
macro_rules! launcher_icons {
    ($($name:literal),* $(,)?) => {
        const ICONS: &[(&str, &[u8])] = &[
            $(($name, include_bytes!(concat!("../vendor/horizon/horizon-theme/icons/glass/", $name, ".svg")))),*
        ];
    };
}
launcher_icons!(
    "cancel-01",
    "computer",
    "computer-terminal-01",
    "copy-01",
    "dashboard-square-01",
    "download-04",
    "folder-01",
    "minus-sign",
    "package-01",
    "play",
    "plus-sign",
    "puzzle",
    "search-01",
    "sliders-horizontal",
    "stop",
);

pub struct Assets;
impl gpui::AssetSource for Assets {
    fn load(&self, path: &str) -> gpui::Result<Option<Cow<'static, [u8]>>> {
        let local: Option<&'static [u8]> = match path {
            "waygate/mark.svg" => Some(include_bytes!("../assets/waygate-mark.svg")),
            "waygate/mod.svg" => Some(include_bytes!("../assets/mod-placeholder.svg")),
            "waygate/maximize.svg" => Some(include_bytes!("../assets/window-maximize.svg")),
            _ => None,
        };
        if let Some(bytes) = local {
            return Ok(Some(Cow::Borrowed(bytes)));
        }
        Ok(path
            .strip_prefix("icons/glass/")
            .and_then(|path| path.strip_suffix(".svg"))
            .and_then(|name| ICONS.iter().find(|(key, _)| *key == name))
            .map(|(_, bytes)| Cow::Borrowed(*bytes)))
    }

    fn list(&self, _path: &str) -> gpui::Result<Vec<SharedString>> {
        Ok(ICONS
            .iter()
            .map(|(name, _)| format!("icons/glass/{name}.svg").into())
            .chain(
                [
                    "waygate/mark.svg",
                    "waygate/mod.svg",
                    "waygate/maximize.svg",
                ]
                .into_iter()
                .map(Into::into),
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
