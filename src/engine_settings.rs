// SPDX-License-Identifier: GPL-3.0-only

use crate::library::{Result, stamp};
use crate::security_policy::SecurityOptions;
use serde::{Deserialize, Serialize};
use std::{fs, io::Write, path::Path, process::Command};

macro_rules! choices {
    ($name:ident, $default:ident, $($id:ident => ($token:literal, $label:literal)),+ $(,)?) => {
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
        #[serde(rename_all = "snake_case")]
        pub enum $name { $($id),+ }
        impl Default for $name {
            fn default() -> Self { Self::$default }
        }
        impl $name {
            pub const ALL: &'static [Self] = &[$(Self::$id),+];
            pub fn token(self) -> &'static str {
                match self { $(Self::$id => $token),+ }
            }
            pub fn label(self) -> &'static str {
                match self { $(Self::$id => $label),+ }
            }
            pub fn parse(token: &str) -> Option<Self> {
                Self::ALL.iter().copied().find(|v| v.token() == token)
            }
        }
    }
}

choices!(Renderer, Vulkan,
    Vulkan => ("vulkan", "Vulkan"),
    Es1 => ("es1", "OpenGL 1 (Legacy)"),
    Gl3 => ("gl3", "OpenGL 3.3 (Deprecated)"),
);

choices!(VulkanPreset, Auto,
    ProVanilla => ("pro_vanilla", "Pro Vanilla"),
    Auto => ("Auto", "Balanced (legacy Auto)"),
    Performance => ("Performance", "Performance"),
    Balanced => ("Balanced", "Balanced"),
    High => ("High", "High"),
);

choices!(GlPreset, High,
    ProVanilla => ("pro_vanilla", "Pro Vanilla"),
    Performance => ("performance", "Performance"),
    Balanced => ("balanced", "Balanced"),
    High => ("high", "High"),
    Ultra => ("ultra", "Ultra"),
);

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum WindowMode {
    #[default]
    Windowed,
    Maximized,
    Fullscreen,
}
impl WindowMode {
    pub const ALL: &'static [Self] = &[Self::Windowed, Self::Maximized, Self::Fullscreen];
    pub fn label(self) -> &'static str {
        match self {
            Self::Windowed => "Windowed",
            Self::Maximized => "Maximized",
            Self::Fullscreen => "Fullscreen",
        }
    }
}

pub const BUDGETS: &[u16] = &[30, 45, 60, 90, 120];
fn default_budget() -> u16 {
    60
}

/// Only launch options without a native on-disk preference belong in the launcher library.
#[derive(Clone, Copy, Debug, Serialize, Deserialize)]
#[serde(default)]
pub struct LaunchOptions {
    pub budget: u16,
    pub trace: bool,
    pub(crate) security: SecurityOptions,
    pub window: WindowMode,
}
impl Default for LaunchOptions {
    fn default() -> Self {
        Self {
            budget: default_budget(),
            trace: false,
            security: SecurityOptions::default(),
            window: WindowMode::Windowed,
        }
    }
}
impl LaunchOptions {
    pub fn target(self) -> u16 {
        if (24..=240).contains(&self.budget) {
            self.budget
        } else {
            default_budget()
        }
    }

    pub fn apply(self, cmd: &mut Command, renderer: Renderer, smoke: bool, aegis_v1: bool) {
        // These are precisely the native Vulkan startup knobs used by Android.
        for key in [
            "CAVER_VULKAN_TARGET_FPS",
            "CAVER_VULKAN_PERF_LOG",
            "CAVER_VULKAN_QUALITY",
            "CAVER_PRO_VANILLA_MSAA",
            "CAVER_QUALITY_PRESET",
            "CAVER_SHADER_PROFILE",
        ] {
            cmd.env_remove(key);
        }
        if renderer == Renderer::Vulkan {
            cmd.env("CAVER_VULKAN_TARGET_FPS", self.target().to_string());
            if self.trace && !smoke && (!aegis_v1 || self.security.requests_render_stats()) {
                cmd.env("CAVER_VULKAN_PERF_LOG", "1");
            }
        }
        self.security.apply(cmd, aegis_v1, smoke);
        if !smoke {
            match self.window {
                WindowMode::Windowed => {}
                WindowMode::Maximized => {
                    cmd.arg("--maximized");
                }
                WindowMode::Fullscreen => {
                    cmd.arg("--fullscreen");
                }
            }
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Performance {
    pub mode: u8,
    pub width: u16,
    pub height: u16,
    pub adaptive: bool,
}
impl Default for Performance {
    fn default() -> Self {
        Self {
            mode: 0,
            width: 0,
            height: 0,
            adaptive: true,
        }
    }
}
impl Performance {
    fn parse(text: &str) -> Option<Self> {
        let mut iter = text.split_whitespace();
        if iter.next()? != "v1" {
            return None;
        }
        let mode = iter.next()?.parse().ok()?;
        let width = iter.next()?.parse().ok()?;
        let height = iter.next()?.parse().ok()?;
        let adaptive = match iter.next()? {
            "0" => false,
            "1" => true,
            _ => return None,
        };
        let boxed = (320..=32768).contains(&width) && (180..=32768).contains(&height);
        let valid_mode = matches!(mode, 0..=2) || ((50..=95).contains(&mode) && mode % 5 == 0);
        (valid_mode && (boxed || (width == 0 && height == 0 && mode != 2))).then_some(Self {
            mode,
            width,
            height,
            adaptive,
        })
    }

    pub fn cap_label(self) -> String {
        match self.mode {
            0 => "Native".into(),
            1 => "Full HD".into(),
            2 => format!("{} × {}", self.width, self.height),
            n => format!("{n}%"),
        }
    }

    pub fn cycle_cap(self) -> u8 {
        match self.mode {
            0 => 1,
            1 => 95,
            55..=95 => self.mode - 5,
            50 if self.width > 0 && self.height > 0 => 2,
            _ => 0,
        }
    }
}

const RENDERER: &str = "render_backend.txt";
const VULKAN: &str = "vulkan_quality.txt";
const GL: &str = "graphics_preset.txt";
const MSAA: &str = "pro_vanilla_msaa.txt";
const PAUSE: &str = "original_pause_menu.txt";
const PERFORMANCE: &str = "desktop_performance.txt";

fn token(path: &Path, name: &str) -> Option<String> {
    fs::read_to_string(path.join(name))
        .ok()
        .map(|s| s.trim().to_owned())
}

const DEPRECATED: &str = "deprecated_renderers.txt";

#[derive(Default)]
pub struct NativeSettings {
    pub deprecated: bool,
    pub saved_renderer: Option<Renderer>,
    pub vulkan: VulkanPreset,
    pub gl: GlPreset,
    pub msaa: bool,
    pub original_pause: bool,
    pub performance: Performance,
}
impl NativeSettings {
    pub fn load(documents: &Path) -> Self {
        let gl = token(documents, GL)
            .and_then(|s| match s.to_ascii_lowercase().as_str() {
                "vanilla" | "provanilla" | "pro-vanilla" => Some(GlPreset::ProVanilla),
                "perf" | "low" => Some(GlPreset::Performance),
                "medium" | "med" => Some(GlPreset::Balanced),
                value => GlPreset::parse(value),
            })
            .unwrap_or_default();
        Self {
            deprecated: token(documents, DEPRECATED).as_deref() == Some("on"),
            saved_renderer: token(documents, RENDERER)
                .as_deref()
                .and_then(Renderer::parse),
            vulkan: token(documents, VULKAN)
                .as_deref()
                .and_then(VulkanPreset::parse)
                .unwrap_or_default(),
            gl,
            msaa: token(documents, MSAA).as_deref() != Some("off"),
            original_pause: matches!(
                token(documents, PAUSE).as_deref(),
                Some("on" | "1" | "true")
            ),
            performance: token(documents, PERFORMANCE)
                .as_deref()
                .and_then(Performance::parse)
                .unwrap_or_default(),
        }
    }

    pub fn renderers(&self, light: bool) -> impl Iterator<Item = Renderer> {
        let deprecated = self.deprecated;
        Renderer::ALL.iter().copied().filter(move |&r| {
            if light {
                r == Renderer::Es1
            } else {
                r != Renderer::Gl3 || deprecated
            }
        })
    }

    pub fn renderer(&self, light: bool) -> Renderer {
        self.renderers(light)
            .find(|&r| Some(r) == self.saved_renderer)
            .unwrap_or(if light { Renderer::Es1 } else { Renderer::Vulkan })
    }
}

#[derive(Clone, Copy, Debug)]
pub enum Change {
    Renderer(Renderer),
    Vulkan(VulkanPreset),
    Gl(GlPreset),
    Msaa(bool),
    OriginalPause(bool),
    Deprecated(bool),
    Performance(Performance),
}

fn atomic_write(directory: &Path, name: &str, bytes: &[u8]) -> Result<()> {
    fs::create_dir_all(directory)?;
    let tmp = directory.join(format!(".{name}.{}-{}.tmp", std::process::id(), stamp()));
    let mut file = fs::OpenOptions::new()
        .create_new(true)
        .write(true)
        .open(&tmp)?;
    let result = file.write_all(bytes).and_then(|()| file.sync_all());
    drop(file);
    let result = result.and_then(|()| fs::rename(&tmp, directory.join(name)));
    if result.is_err() {
        let _ = fs::remove_file(&tmp);
    }
    Ok(result?)
}

pub fn write(documents: &Path, change: Change) -> Result<()> {
    let status = |on| if on { "on" } else { "off" };
    let (name, value) = match change {
        Change::Renderer(r) => (RENDERER, r.token().to_owned()),
        Change::Vulkan(p) => (VULKAN, p.token().to_owned()),
        Change::Gl(p) => (GL, p.token().to_owned()),
        Change::Deprecated(on) => (DEPRECATED, status(on).into()),
        Change::Msaa(on) => (MSAA, status(on).into()),
        Change::OriginalPause(on) => (PAUSE, status(on).into()),
        Change::Performance(p) => (
            PERFORMANCE,
            format!(
                "v1 {} {} {} {}",
                p.mode,
                p.width,
                p.height,
                u8::from(p.adaptive)
            ),
        ),
    };
    atomic_write(
        documents,
        name,
        format!(
            "{value}
"
        )
        .as_bytes(),
    )
}

/// Copy just the native preferences this interface edits, not game progress or logs.
pub fn copy_preferences(from: &Path, to: &Path) -> Result<()> {
    for name in [RENDERER, VULKAN, GL, MSAA, PAUSE, PERFORMANCE, DEPRECATED] {
        match fs::read(from.join(name)) {
            Ok(bytes) => atomic_write(to, name, &bytes)?,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
            Err(e) => return Err(e.into()),
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sources_match_engine_and_do_not_replace_explicit_choice() -> Result<()> {
        let root = std::env::temp_dir().join(format!("waygate-engine-settings-{}", stamp()));
        let saves = root.join("saves");
        assert_eq!(
            NativeSettings::load(&saves).renderer(false),
            Renderer::Vulkan
        );
        assert_eq!(NativeSettings::load(&saves).renderer(true), Renderer::Es1);
        write(&saves, Change::Renderer(Renderer::Gl3))?;
        assert_eq!(NativeSettings::load(&saves).renderer(false), Renderer::Vulkan);
        write(&saves, Change::Deprecated(true))?;
        assert_eq!(NativeSettings::load(&saves).renderer(false), Renderer::Gl3);
        write(&saves, Change::Vulkan(VulkanPreset::High))?;
        write(&saves, Change::Gl(GlPreset::Ultra))?;
        write(&saves, Change::Msaa(false))?;
        write(&saves, Change::OriginalPause(true))?;
        let perf = Performance {
            mode: 75,
            adaptive: false,
            ..Default::default()
        };
        write(&saves, Change::Performance(perf))?;
        let copy = root.join("copy");
        copy_preferences(&saves, &copy)?;
        let set = NativeSettings::load(&copy);
        assert_eq!(set.renderer(false), Renderer::Gl3);
        write(&copy, Change::Deprecated(false))?;
        assert_eq!(NativeSettings::load(&copy).renderer(false), Renderer::Vulkan);
        assert_eq!(set.vulkan, VulkanPreset::High);
        assert_eq!(set.gl, GlPreset::Ultra);
        assert!(!set.msaa);
        assert!(set.original_pause);
        assert_eq!(set.performance, perf);
        assert_eq!(
            fs::read_to_string(copy.join(PERFORMANCE))?,
            "v1 75 0 0 0
"
        );
        fs::remove_dir_all(root)?;
        Ok(())
    }

    #[test]
    fn renderer_choices_follow_profile_and_runtime() {
        use Renderer::*;
        let mut settings = NativeSettings::default();
        assert!(settings.renderers(false).eq([Vulkan, Es1]));
        settings.deprecated = true;
        assert!(settings.renderers(false).eq([Vulkan, Es1, Gl3]));
        assert!(settings.renderers(true).eq([Es1]));
    }

    #[test]
    fn legacy_debug_settings_and_invalid_profile_names_do_not_elevate() -> Result<()> {
        use crate::security_policy::RequestedProfile;
        let old: LaunchOptions=serde_json::from_str(r#"{"enable_cheats":true,"debug_tools":true,"trace":true,"budget":90}"#)?;
        assert_eq!(old.security.profile,RequestedProfile::Protected);
        assert_eq!(old.target(),90);
        let saved=serde_json::to_string(&old)?;
        assert!(!saved.contains("enable_cheats") && !saved.contains("debug_tools"));
        let malformed: LaunchOptions=serde_json::from_str(r#"{"security":{"profile":"all_privileges","terminal_listen":true}}"#)?;
        assert_eq!(malformed.security.profile,RequestedProfile::Protected);
        let args=|options:LaunchOptions,capable:bool,smoke:bool| {
            let mut cmd=Command::new("engine");
            options.apply(&mut cmd,Renderer::Vulkan,smoke,capable);
            cmd.get_args().map(|a|a.to_string_lossy().into_owned()).collect::<Vec<_>>()
        };
        for opts in [old, malformed] {
            let flags=args(opts,true,false);
            assert_eq!(flags,vec!["--aegis-policy","protected","--aegis-diagnostics","0","--no-console"]);
            assert_eq!(args(opts,false,false),vec!["--no-console"]);
        }
        let mut dev=old;
        dev.security.select(RequestedProfile::Developer);
        dev.security.terminal_listen=true;
        assert_eq!(args(dev,true,false),vec!["--aegis-policy","developer","--aegis-diagnostics","0","--aegis-terminal-listen"]);
        assert_eq!(args(dev,false,false),vec!["--no-console"]);
        assert_eq!(args(dev,true,true),vec!["--aegis-policy","protected","--aegis-diagnostics","0","--no-console"]);
        dev.security.select(RequestedProfile::Explicit);
        assert!(!dev.security.terminal_listen);
        dev.security.collision=true;
        assert_eq!(args(dev,true,false),vec!["--aegis-policy","explicit","--aegis-diagnostics","15","--no-console"]);
        dev.security.world_only=true;
        dev.security.hud=false;
        assert_eq!(args(dev,true,false),vec!["--aegis-policy","explicit","--aegis-diagnostics","24","--no-console"]);
        let mut cmd=Command::new("engine");
        old.apply(&mut cmd,Renderer::Vulkan,false,true);
        assert!(cmd.get_envs().any(|(k,v)|k=="CAVER_VULKAN_PERF_LOG"&&v.is_none()));
        Ok(())
    }
    #[test]
    fn adaptation_is_not_the_renderer() {
        assert_eq!(Performance::parse("v1 2 1920 1080 0").unwrap().mode, 2);
        assert!(Performance::parse("v1 2 0 0 1").is_none());
        let mut cmd = Command::new("recaver");
        LaunchOptions {
            budget: 90,
            trace: true,
            security: SecurityOptions::default(),
            window: WindowMode::Fullscreen,
        }
        .apply(&mut cmd, Renderer::Vulkan, false, true);
        assert!(
            cmd.get_envs()
                .any(|(k, v)| k == "CAVER_VULKAN_TARGET_FPS" && v.is_some_and(|x| x == "90"))
        );
        assert!(cmd.get_args().any(|x| x == "--fullscreen"));
    }
}
