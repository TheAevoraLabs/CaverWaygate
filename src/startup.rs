// SPDX-License-Identifier: GPL-3.0-only
use serde::Deserialize;
use std::{io::Write, path::Path};

#[derive(Deserialize, Debug)]
struct Event {
    id: String,
    phase: String,
    #[serde(default)]
    category: String,
    #[serde(default)]
    argument: String,
    #[serde(default)]
    resolved: String,
    #[serde(default)]
    detail: String,
}

#[derive(Default)]
pub(crate) struct Startup {
    latest: Option<Event>,
    presented: bool,
}
impl Startup {
    pub fn record(&mut self, raw: &str, id: &str, log: &mut impl Write) {
        if raw.len() > 131072 {
            return;
        }
        let Ok(event) = serde_json::from_str::<Event>(raw) else {
            return;
        };
        if event.id != id || event.phase.is_empty() {
            return;
        }
        let _ = writeln!(log, "RCSP/1 startup-v1 {raw}");
        self.presented |= event.phase == "first-frame" && event.category.is_empty();
        if !self.presented || event.phase == "first-frame" {
            self.latest = Some(event);
        }
    }
    pub fn ready(&self, required:bool) -> bool {
        (!required && self.latest.is_none()) || self.presented
    }
    pub fn failure(&self, assets: &Path) -> Option<String> {
        let e = self.latest.as_ref()?;
        if self.presented && e.category.is_empty() {
            return None;
        }
        let mut result = format!("Startup stopped during {}. {}", e.phase, e.detail);
        if e.category == "assets" || e.phase == "resources" {
            let reason = if Path::new(&e.argument) != assets {
                "ReCaver received a different asset argument. Check the engine path handling before reimporting.".to_owned()
            } else if let Err(err) = crate::assets::startup(assets) {
                format!("Waygate cannot read the registered startup scene. {err}")
            } else if assets.canonicalize().ok() != Path::new(&e.resolved).canonicalize().ok() {
                "ReCaver resolved a different resource root. Check path resolution before reimporting.".to_owned()
            } else {
                "Waygate can read the startup scene. Check engine access and scene requirements."
                    .to_owned()
            };
            result.push_str(&format!(
                "\n{reason}\nRegistered and sent: {}\nReceived: {}\nResolved: {}",
                assets.display(),
                e.argument,
                e.resolved
            ));
        } else if e.category == "renderer" {
            result.push_str(
                " Check the selected renderer and driver. No automatic retry was attempted.",
            );
        }
        Some(result)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn old_engines_and_foreign_events_do_not_gate_readiness() {
        let mut s = Startup::default();
        for line in ["bad", r#"{"id":"other","phase":"resources"}"#] {
            s.record(line, "a", &mut Vec::new());
        }
        assert!(s.ready(false));
        s.record(
            r#"{"id":"a","phase":"resources","argument":"wrong"}"#,
            "a",
            &mut Vec::new(),
        );
        assert!(!s.ready(false));
        assert!(
            s.failure(Path::new("é"))
                .unwrap()
                .contains("different asset argument")
        );
        s.record(r#"{"id":"a","phase":"first-frame"}"#, "a", &mut Vec::new());
        assert!(s.ready(false));
        assert!(s.failure(Path::new("é")).is_none());
    }
}

pub(crate) fn recovery(
    lib: &crate::library::Library,
    message: String,
) -> crate::ui::diagnostics::DiagnosticReport {
    use crate::ui::diagnostics::{
        CheckStatus, DiagnosticCheck, DiagnosticReport, RecoveryActionDescriptor,
    };
    let profile = lib.profile();
    let exe = lib.engine(profile.light);
    let assets = crate::assets::startup(&lib.assets);
    let engine = exe.is_file();
    let action = |id: &str, label: &str, primary: bool| RecoveryActionDescriptor {
        id: id.into(),
        label: label.into(),
        description: label.into(),
        primary,
        destructive: false,
    };
    let mut checks = vec![DiagnosticCheck {
        id: "executable".into(),
        title: "Engine executable".into(),
        status: if engine {
            CheckStatus::Passed
        } else {
            CheckStatus::Failed
        },
        summary: if engine {
            "File present"
        } else {
            "File missing"
        }
        .into(),
        technical_detail: Some(exe.display().to_string()),
    }];
    let missing = assets.is_err();
    checks.push(DiagnosticCheck {
        id: "assets".into(),
        title: "Default startup scene".into(),
        status: if missing {
            CheckStatus::Failed
        } else {
            CheckStatus::Passed
        },
        summary: if missing {
            "Could not read menu.scene"
        } else {
            "Waygate can read menu.scene"
        }
        .into(),
        technical_detail: assets.err().map(|e| e.to_string()),
    });
    checks.push(DiagnosticCheck {
        id: "session".into(),
        title: "Engine session".into(),
        status: CheckStatus::Failed,
        summary: "The engine could not complete this session.".into(),
        technical_detail: Some(message.clone()),
    });
    let mut actions = vec![
        action("open_asset_settings", "Manage assets", missing && engine),
        action(
            "open_engine_settings",
            "Engine settings",
            !missing || !engine,
        ),
    ];
    if engine {
        actions.push(action("verify_engine", "Verify engine", false));
    }
    if missing || message.to_lowercase().contains("asset") || message.contains("resources") {
        if !lib.assets.as_os_str().is_empty() {
            actions.push(action("verify_assets","Verify assets",false));
        }
        actions.push(action("locate_assets","Locate resources",false));
        if missing {
            actions.push(action("force_reimport","Import fresh assets",false));
        }
    }
    if !lib.runtimes.external && (!engine || message.to_lowercase().contains("engine")) {
        let mut repair=action("repair_engine","Reinstall managed engine",false);
        repair.destructive=true;
        actions.push(repair);
    }
    if ["renderer","vulkan","opengl","present","window"].iter().any(|k|message.to_lowercase().contains(k)){
        actions.push(action("renderer_settings","Change renderer",false));
    }
    DiagnosticReport {
        title: "ReCaver session failed".into(),
        explanation: if !engine {
            "Select an installed engine or repair the managed installation.".into()
        } else if missing {
            "Check the resources folder before trying again.".into()
        } else {
            message
                .lines()
                .next()
                .unwrap_or("Check the session details.")
                .to_owned()
        },
        timestamp: crate::library::stamp().to_string(),
        waygate_version: env!("CARGO_PKG_VERSION").into(),
        profile_name: profile.title.clone(),
        runtime_label: profile.engine_profile().label().into(),
        checks,
        actions,
        technical_log: message,
    }
}
