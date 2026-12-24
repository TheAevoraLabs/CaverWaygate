// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

#[path = "diagnostics.rs"]
pub mod diagnostics;
pub mod asset_manager;
pub mod engine_panel;
pub mod graphics_compat;
pub mod health_panel;
pub mod import_progress;
pub mod recovery;

use crate::desktop;
use crate::engine_settings::{self, Change, GlPreset, Renderer, VulkanPreset, WindowMode};
use crate::horizon::{self, icon, white};
use crate::library::{
    EngineProfile, ForeignModAction, LaunchOutcome, LaunchStatus, Library, NativeModWarning, SessionCommand,
};
use crate::scenery::Dusk;
use crate::security_policy::{self, CredentialState, RequestedProfile, SessionPolicy};
use crate::swordfare::{Presentation, Resolution};
use gpui::{prelude::*, *};
use horizon_launcher_scenery::glass;
use std::sync::mpsc::{Receiver, Sender, channel};
use std::{path::PathBuf, sync::Arc};
#[derive(Clone)]
enum CommandUi {
    Play,
    NativeDecision(bool),
    RememberEngine,
    Glass,
    Motion,
    RegisterDesktop,
    External(bool),
    Beta(bool),
    Update(bool),
    RegisterEngine(bool),
    SelectEngine(usize),
    Backup,
    Refresh,
    Install(usize),
    Details(usize),
    LaunchProfile(usize),
    Engine(EngineProfile),
    RegisterLegacy,
    LegacyDecision(bool),
    LegacyBackup,
    Native(Change),
    SwordfareResolution(Resolution),
    LegacyPresentation(Presentation),
    LegacyEdgeSmoothing(bool),
    Budget(u16),
    GpuTrace(bool),
    SecurityProfile(RequestedProfile),
    DiagnosticsHud(bool),
    DiagnosticsCollision(bool),
    DiagnosticsWorldOnly(bool),
    DeveloperTerminal(bool),
    PasteDeveloperCredential,
    RemoveDeveloperCredential,
    WindowMode(WindowMode),
    SettingsTab(bool),
    Profile(usize),
    Page(usize),
    Toggle(usize),
    Add(PathBuf),
    Restore(PathBuf),
    Duplicate,
    DeleteProfile,
    DeleteProfileDecision(bool),
    Folder,
    Pick(bool),
    PickReplacement,
    CopyLog,
    VerifyEngine,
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
enum UiSessionEvent {
    Status(LaunchStatus),
    Ended(std::result::Result<String, String>),
}

struct Home {
    detail: Option<usize>,
    query: String,
    focus: FocusHandle,
    scene: Entity<Dusk>,
    swordigo_icon: Arc<Image>,
    launcher_icon: Arc<Image>,
    frost_size: Option<Size<Pixels>>,
    page: usize,
    engine_tab: bool,
    log: String,
    elapsed: Option<std::time::Instant>,
    lib: Library,
    message: String,
    stop: Option<Sender<SessionCommand>>,
    native_warning: Option<NativeModWarning>,
    engine_warning: Option<String>,
    engine_trust_warning: bool,
    session_policy: Option<SessionPolicy>,
    credential_status: Option<(PathBuf, CredentialState)>,
    legacy_display_window: Option<AnyWindowHandle>,
    delete_profile: Option<usize>,
    legacy_warning: bool,
    legacy_approved: bool,
    events: Receiver<UiSessionEvent>,
    sender: Sender<UiSessionEvent>,
    busy: bool,
    checked: [bool; 2],
    play_after_check: bool,
    recovery: recovery::RecoveryUiState,
    import_state: import_progress::ImportProgressSnapshot,
    graphics_report: Option<graphics_compat::GraphicsCompatReport>,
    verified_assets: Option<(PathBuf, String)>,
    verified_engine: Option<PathBuf>,
    engine_version: Option<(PathBuf, Option<String>)>,
    engine_version_loading: Option<PathBuf>,
    confirm_remove_stale: bool,
    health: health_panel::HealthMonitorState,
}
impl Home {
    fn action(&mut self, action: CommandUi, cx: &mut Context<Self>) {
        if let Some(index) = self.delete_profile {
            if let CommandUi::DeleteProfileDecision(confirm) = action {
                self.delete_profile = None;
                if confirm && self.lib.selected == index {
                    self.work(cx, move |lib| {
                        lib.archive_profile(index)?;
                        Ok("Profile removed. Its files are in deleted-profiles.")
                    });
                }
            }
            return;
        }
        if self.legacy_warning {
            if self.busy { return; }
            match action {
                CommandUi::LegacyDecision(allow) => {
                    self.legacy_warning = false;
                    self.legacy_approved = allow;
                    if allow { self.action(CommandUi::Play, cx); }
                }
                CommandUi::LegacyBackup => {
                    // Keep the warning open; backing up is not consent to launch.
                    self.work(cx, |lib| { lib.backup()?; Ok("Backup created") });
                }
                _ => {}
            }
            return;
        }
        if matches!(action,CommandUi::RememberEngine) {
            if self.engine_trust_warning && self.engine_warning.take().is_some()
                && let Some(stop)=&self.stop {
                self.engine_trust_warning=false;
                let _=stop.send(SessionCommand::TrustEngineExact);
                self.message="Trusting exact engine copy and continuing".into();
            }
            return;
        }
        if let CommandUi::NativeDecision(allow) = action {
            self.engine_trust_warning=false;
            if (self.native_warning.take().is_some() || self.engine_warning.take().is_some())
                && let Some(stop) = &self.stop
            {
                let _ = stop.send(if allow {
                    SessionCommand::Continue
                } else {
                    SessionCommand::Stop
                });
                self.message = if allow {
                    "Continuing launch"
                } else {
                    "Cancelling launch"
                }
                .into();
            }
            return;
        }
        if self.native_warning.is_some() || self.engine_warning.is_some() {
            return;
        }
        if self.busy && !matches!(action, CommandUi::Page(_) | CommandUi::SettingsTab(_)) {
            return;
        }
        use CommandUi::*;
        match action {
            NativeDecision(_) | RememberEngine | LegacyDecision(_) | LegacyBackup | DeleteProfileDecision(_) => return,
            DeleteProfile => {
                if self.stop.is_none() && self.lib.profiles.len() > 1 {
                    self.delete_profile = Some(self.lib.selected);
                }
                return;
            }
            SettingsTab(engine) => {
                self.engine_tab = engine;
                return;
            }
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
            CopyLog => {
                let exe = self.lib.engine(self.lib.profile().light);
                let roots = [
                    (self.lib.assets.as_path(), "<resources>"),
                    (self.lib.root.as_path(), "<library>"),
                    (exe, "<engine>"),
                ];
                let redacted = diagnostics::redact_text_with_roots(&self.log, &roots);
                cx.write_to_clipboard(ClipboardItem::new_string(redacted));
                self.message = "Redacted session log copied to clipboard".into();
                return;
            }
            VerifyEngine => {
                let light = self.lib.profile().light;
                let path = self.lib.engine(light).to_path_buf();
                let selected = self.lib.selected;
                let req_rev = self.health.revision;
                let managed = !self.lib.runtimes.external;
                let runtime_label = if light { "ReCaver Light" } else { "ReCaver Nightly" }.to_owned();
                let profile_name = self.lib.profile().title.clone();
                if self.busy || self.stop.is_some() {
                    return;
                }
                self.busy = true;
                self.message = "Verifying engine installation…".into();
                let lib = self.lib.clone();
                cx.notify();
                cx.spawn(async move |this, cx| {
                    let result = cx
                        .background_executor()
                        .spawn(async move {
                            match lib.inspect_selected_engine(light) {
                                Ok((probed_light, preflight, _structured, version, warning)) => {
                                    Ok((path, probed_light, preflight, version, warning,
                                        lib.selected_engine_trust_label(light).unwrap_or("Trust changed during verification")))
                                }
                                Err(err) => {
                                    let exists = path.is_file();
                                    Err((path, exists, err.to_string()))
                                }
                            }
                        })
                        .await;
                    let _ = this.update(cx, |s, cx| {
                        s.busy = false;
                        // Discard stale verification results if selection or revision changed.
                        if s.lib.selected != selected || s.health.revision != req_rev {
                            cx.notify();
                            return;
                        }
                        match result {
                            Ok((verified_path, probed_light, preflight, version, warning, trust)) => {
                                s.verified_engine = warning.is_none().then(|| verified_path.clone());
                                s.engine_version = Some((verified_path, version));
                                s.message = format!(
                                    "Engine detected ({}, native preflight: {}) · {}{}",
                                    if probed_light { "Light" } else { "Nightly" },
                                    if preflight { "yes" } else { "no" },
                                    trust,
                                    warning.map(|w| format!(" · {w}")).unwrap_or_default()
                                );
                            }
                            Err((bad_path, bad_exists, err_text)) => {
                                s.verified_engine = None;
                                s.engine_version = None;
                                s.message = "Engine detection incomplete; manual launch remains available".into();
                                let mut actions = vec![diagnostics::RecoveryActionDescriptor {
                                    id: "open_engine_settings".into(),
                                    label: "Open engine settings".into(),
                                    description: "Review or re-register the configured runtime.".into(),
                                    primary: !managed,
                                    destructive: false,
                                }];
                                if managed {
                                    actions.insert(
                                        0,
                                        diagnostics::RecoveryActionDescriptor {
                                            id: "repair_engine".into(),
                                            label: "Repair managed engine".into(),
                                            description: "Reinstall the managed engine executable.".into(),
                                            primary: true,
                                            destructive: false,
                                        },
                                    );
                                }
                                s.recovery.open(diagnostics::DiagnosticReport {
                                    title: "Engine verification failed".into(),
                                    explanation: format!(
                                        "{runtime_label} could not be fully detected. Play remains available for a manually selected executable; repair or inspect genuine errors."
                                    ),
                                    timestamp: format!("{}", crate::library::stamp()),
                                    waygate_version: env!("CARGO_PKG_VERSION").into(),
                                    profile_name,
                                    runtime_label,
                                    checks: vec![
                                        diagnostics::DiagnosticCheck {
                                            id: "engine-exists".into(),
                                            title: "Executable present".into(),
                                            status: if bad_exists {
                                                diagnostics::CheckStatus::Passed
                                            } else {
                                                diagnostics::CheckStatus::Failed
                                            },
                                            summary: bad_path.display().to_string(),
                                            technical_detail: None,
                                        },
                                        diagnostics::DiagnosticCheck {
                                            id: "engine-probe".into(),
                                            title: "Trusted identity & capabilities check".into(),
                                            status: diagnostics::CheckStatus::Failed,
                                            summary: "Verification did not complete successfully.".into(),
                                            technical_detail: Some(err_text),
                                        },
                                    ],
                                    actions,
                                    technical_log: format!(
                                        "Target: {}\nPath: {}",
                                        env!("WAYGATE_TARGET"),
                                        bad_path.display()
                                    ),
                                });
                            }
                        }
                        s.refresh_health(cx);
                        cx.notify();
                    });
                })
                .detach();
                return;
            }
            RegisterDesktop => {
                self.message = match desktop::register() {
                    Ok(message) => message.into(),
                    Err(err) => format!("Could not add shortcut: {err}"),
                };
                return;
            }
            Glass => self.lib.solid_panels = !self.lib.solid_panels,
            Motion => self.lib.reduce_motion = !self.lib.reduce_motion,
            Play => {
                if let Some(stop) = &self.stop {
                    let _ = stop.send(SessionCommand::Stop);
                    self.message = "Stopping game".into();
                    return;
                }
                let choice = self.lib.profile().engine_profile();
                if choice == EngineProfile::Legacy {
                    if !crate::swordfare::available() {
                        self.engine_tab = true;
                        self.page = 6;
                        self.message = crate::swordfare::unavailable_message().into();
                        return;
                    }
                    if self.lib.legacy_engine().is_none() {
                        self.engine_tab = true;
                        self.page = 6;
                        self.message = "Add the original ARM64 engine library first".into();
                        return;
                    }
                    if !std::mem::take(&mut self.legacy_approved) {
                        self.message.clear();
                        self.legacy_warning = true;
                        return;
                    }
                }
                if choice.uses_recaver_settings()
                    && let Some(h) = self.health.current_for(self.lib.selected)
                {
                    use crate::installation_health::HealthState;
                    if h.registration == HealthState::StaleRegistration
                        || matches!(
                            h.engine.state,
                            HealthState::Missing
                                | HealthState::NotFile
                                | HealthState::Unreadable
                        )
                    {
                        let reason = if h.registration == HealthState::StaleRegistration {
                            "Library metadata changed externally. Reload library before launching."
                        } else if matches!(
                            h.engine.state,
                            HealthState::Missing
                                | HealthState::NotFile
                                | HealthState::Unreadable
                        ) {
                            "The selected engine file is missing or unreadable. Locate or select another executable."
                        } else {
                            "Configured assets directory is missing or unreadable."
                        };
                        self.message = reason.into();
                        let report = recovery::report_from_health_snapshot(
                            h,
                            reason,
                            env!("CARGO_PKG_VERSION"),
                            &self.lib.profile().title,
                            choice.label(),
                            !self.lib.runtimes.external,
                            format!("{}", crate::library::stamp()),
                        );
                        self.recovery.open(report);
                        return;
                    }
                }
                let _ = self.play_after_check;
                self.play_after_check = false;
                self.graphics_report = None;
                let lib = self.lib.clone();
                let events = self.sender.clone();
                let (tx, rx) = channel();
                if choice == EngineProfile::Legacy {
                    tx.send(SessionCommand::LegacySaveRiskAccepted).expect("session receiver exists");
                }
                self.stop = Some(tx);
                self.elapsed = Some(std::time::Instant::now());
                self.session_policy = None;
                self.message = "Starting engine".into();
                std::thread::spawn(move || {
                    let result = lib.launch(
                        false,
                        |s| {
                            let _ = events.send(UiSessionEvent::Status(s));
                        },
                        rx,
                    );
                    let _ = events.send(UiSessionEvent::Ended(match result {
                        Ok(LaunchOutcome::Closed) => Ok("Game closed".into()),
                        Ok(LaunchOutcome::Cancelled) => Ok("Launch cancelled".into()),
                        Ok(LaunchOutcome::Detached) => Ok("Standalone process left running; close it normally".into()),
                        Err(e) => Err(e.to_string()),
                    }));
                });
                self.watch(cx);
                return;
            }
            _ if self.stop.is_some() => {
                self.message = "Stop the game to change profiles".into();
                return;
            }
            External(mode) => {
                self.lib.runtimes.external = mode;
                self.save_and_invalidate_health(cx);
                return;
            }
            Beta(beta) => {
                self.lib.beta = beta;
                self.checked = [false; 2];
                self.save_and_invalidate_health(cx);
                return;
            }
            Update(launcher) => {
                let (tx, rx) = channel();
                cx.spawn(async move |this, cx| {
                    loop {
                        cx.background_executor()
                            .timer(std::time::Duration::from_millis(120))
                            .await;
                        if !this
                            .update(cx, |s, cx| {
                                if let Some((done, total)) = rx.try_iter().last()
                                    && s.busy
                                {
                                    s.message = format!("Downloading · {}%", done * 100u64 / total);
                                    cx.notify();
                                }
                                s.busy
                            })
                            .unwrap_or(false)
                        {
                            break;
                        }
                    }
                })
                .detach();
                self.work(cx, move |lib| {
                    lib.update(launcher, &|a, b| {
                        let _ = tx.send((a, b));
                    })
                });
                self.message = "Checking signed catalog…".into();
                return;
            }
            SelectEngine(index) => {
                match self.lib.select_registered_engine(index) {
                    Ok(()) => {
                        self.message = "Selected registered engine".into();
                        self.health.bump_revision();
                        self.refresh_health(cx);
                    }
                    Err(e) => self.message = e.to_string(),
                }
                return;
            }
            RegisterEngine(manage) => {
                let paths = cx.prompt_for_paths(PathPromptOptions {
                    files: true,
                    directories: false,
                    multiple: false,
                    prompt: Some("Select engine executable".into()),
                });
                cx.spawn(async move |this, cx| {
                    if let Ok(Ok(Some(paths))) = paths.await
                        && let Some(path) = paths.into_iter().next()
                    {
                        let _ = this.update(cx, |s, cx| {
                            s.work(cx, move |lib| {
                                if manage {
                                    return lib.manage_local(&path);
                                }
                                lib.register(&path)?;
                                Ok("External engine registered")
                            })
                        });
                    }
                })
                .detach();
                return;
            }
            Pick(_) | PickReplacement => {
                let folder=matches!(action,Pick(true));
                let assets_only=matches!(action,PickReplacement);
                let paths = cx.prompt_for_paths(PathPromptOptions {
                    files: !folder,
                    directories: folder,
                    multiple: false,
                    prompt: Some("Import".into()),
                });
                cx.spawn(async move |this, cx| {
                    if let Ok(Ok(Some(p))) = paths.await {
                        let _ = this.update(cx, |s, cx| s.import(p, assets_only, cx));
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
                    if lib.profile().blocked_reason().is_some() {
                        Ok("Added to library · desktop port required")
                    } else {
                        Ok("Installed in a new profile")
                    }
                });
                return;
            }
            Engine(engine) => {
                self.lib.profiles[self.lib.selected].choose_engine(engine);
                self.save_and_invalidate_health(cx);
                return;
            }
            RegisterLegacy => {
                let package = cx.prompt_for_paths(PathPromptOptions {
                    files: true, directories: false, multiple: false,
                    prompt: Some("Select the stock Android ARM64 libswordigo.so (Swordigo 1.4.13)".into()),
                });
                cx.spawn(async move |this, cx| {
                    let Ok(Ok(Some(paths))) = package.await else { return; };
                    let Some(package) = paths.into_iter().next() else { return; };
                    let _ = this.update(cx, |s, cx| s.work(cx, move |lib| {
                        lib.import_legacy_stock(&package)?;
                        Ok("Legacy engine saved")
                    }));
                }).detach();
                return;
            }
            Native(change) => {
                self.message = match self.lib.set_engine_settings(change) {
                    Ok(()) => "Saved for the next game launch".into(),
                    Err(err) => format!("Could not save engine settings: {err}"),
                };
                return;
            }
            SwordfareResolution(resolution) => {
                self.message = match self.lib.set_swordfare_resolution(resolution) {
                    Ok(()) => "Launch resolution saved for the next Legacy session".into(),
                    Err(err) => format!("Could not save launch resolution: {err}"),
                };
                return;
            }
            LegacyPresentation(mode) => {
                self.message = match self.lib.set_legacy_presentation(mode) {
                    Ok(()) => "Legacy display mode saved".into(),
                    Err(err) => format!("Could not save display mode: {err}"),
                };
                return;
            }
            LegacyEdgeSmoothing(enabled) => {
                self.message = match self.lib.set_legacy_edge_smoothing(enabled) {
                    Ok(()) => "Legacy edge smoothing saved for the next launch".into(),
                    Err(err) => format!("Could not save edge smoothing: {err}"),
                };
                return;
            }
            Budget(fps) => self.lib.profiles[self.lib.selected].launch_options.budget = fps,
            SecurityProfile(mode) => {
                if !self.lib.profile().engine_profile().uses_recaver_settings() {
                    self.message = "AEGIS does not apply to Legacy".into();
                    return;
                }
                if mode == RequestedProfile::Developer
                    && security_policy::credential_state(&self.lib.dir()) != CredentialState::Present {
                    self.message = "Paste a signed developer credential before requesting Developer Mode".into();
                    return;
                }
                self.lib.profiles[self.lib.selected].launch_options.security.select(mode);
                self.message = "AEGIS request saved; the native engine decides at next launch".into();
            }
            DiagnosticsHud(on) => self.lib.profiles[self.lib.selected].launch_options.security.hud = on,
            DiagnosticsCollision(on) => self.lib.profiles[self.lib.selected].launch_options.security.collision = on,
            DiagnosticsWorldOnly(on) => self.lib.profiles[self.lib.selected].launch_options.security.world_only = on,
            DeveloperTerminal(on) => self.lib.profiles[self.lib.selected].launch_options.security.terminal_listen = on,
            PasteDeveloperCredential => {
                // Read only on an explicit user click. Never display, log,
                // serialize in library.json, or pass clipboard text to a child.
                let item = cx.read_from_clipboard();
                let result = item.as_ref().and_then(|item| {
                    if let [ClipboardEntry::String(_)] = item.entries() { item.text() } else { None }
                });
                if let Some(text) = result {
                    self.credential_status = None;
                    self.work(cx, move |lib| {
                        lib.store_developer_credential(&text)?;
                        Ok("Credential saved privately. Request Developer Mode separately; native validation occurs on launch.")
                    });
                } else {
                    self.message = "Copy one signed developer credential as text, then use Paste".into();
                }
                return;
            }
            RemoveDeveloperCredential => {
                self.credential_status = None;
                self.work(cx, |lib| {
                    lib.remove_developer_credential()?;
                    lib.profiles[lib.selected].launch_options.security.select(RequestedProfile::Protected);
                    lib.save()?;
                    Ok("Credential removed. Protected profile requested for next launch")
                });
                return;
            }
            GpuTrace(enabled) => {
                self.lib.profiles[self.lib.selected].launch_options.trace = enabled
            }
            WindowMode(mode) => self.lib.profiles[self.lib.selected].launch_options.window = mode,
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
                self.save_and_invalidate_health(cx);
                return;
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
                s.play_after_check = false;
                s.health.bump_revision();
                s.refresh_health(cx);
                cx.notify()
            });
        })
        .detach();
    }
    fn import(&mut self, paths: Vec<PathBuf>, assets_only: bool, cx: &mut Context<Self>) {
        if self.busy || self.stop.is_some() {
            return;
        }
        let source_label = paths
            .first()
            .and_then(|p| p.file_name())
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_else(|| format!("{} item(s)", paths.len()));
        self.import_state = import_progress::ImportProgressSnapshot {
            phase: import_progress::ImportPhase::Discovering,
            source_label,
            message: "Inspecting archive structure…".into(),
            ..Default::default()
        };
        let count = std::sync::Arc::new(std::sync::Mutex::new((0usize, 0u64, String::new(), false)));
        let progress = count.clone();
        cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor()
                    .timer(std::time::Duration::from_millis(100))
                    .await;
                if !this
                    .update(cx, |s, cx| {
                        if let Ok(state) = progress.lock() && s.busy && state.0 > 0 {
                            let (files, bytes, item, validating) = &*state;
                            s.import_state.phase = if *validating {
                                import_progress::ImportPhase::Validating
                            } else {
                                import_progress::ImportPhase::Extracting
                            };
                            s.import_state.files_done = *files;
                            s.import_state.bytes_done = *bytes;
                            s.import_state.current_item = item.clone();
                            s.import_state.message = s.import_state.phase.label().to_owned();
                            s.message = s.import_state.message.clone();
                            cx.notify();
                        }
                        s.busy
                    })
                    .unwrap_or(false)
                {
                    break;
                }
            }
        })
        .detach();
        self.busy = true;
        self.message = "Working…".into();
        cx.notify();
        let mut lib = self.lib.clone();
        let count_bg = count.clone();
        cx.spawn(async move |this, cx| {
            let (lib, result) = cx
                .background_executor()
                .spawn(async move {
                    let res: std::result::Result<&'static str, String> = (|| {
                        let mut message = "Import complete";
                        for path in paths {
                            let progress=|files, bytes, item:&str, validating| {
                                    if let Ok(mut snapshot) = count_bg.lock() {
                                        *snapshot = (files, bytes, item.to_owned(), validating);
                                    }
                                };
                            message = if assets_only {lib.import_assets_detailed(&path,&progress)} else {lib.import_detailed(&path,&progress)}
                                .map_err(|e| e.to_string())?;
                        }
                        Ok(message)
                    })();
                    (lib, res)
                })
                .await;
            let _ = this.update(cx, |s, cx| {
                s.lib = lib;
                s.busy = false;
                let (files_done, bytes, _, _) = count.lock().map(|state| state.clone()).unwrap_or_default();
                s.import_state.bytes_done = bytes;
                s.import_state.current_item.clear();
                match result {
                    Ok(msg) => {
                        s.message = msg.to_string();
                        s.import_state.phase = import_progress::ImportPhase::Completed;
                        s.import_state.files_done = files_done;
                        s.import_state.message = msg.to_string();
                        s.import_state.error = None;
                    }
                    Err(err) => {
                        let err_text = err.to_string();
                        s.message = err_text.clone();
                        s.import_state.phase = import_progress::ImportPhase::Failed;
                        s.import_state.files_done = files_done;
                        s.import_state.message = "Import could not finish.".into();
                        s.import_state.error = Some(import_progress::ImportErrorInfo {
                            summary: "Archive import failed".into(),
                            hint: "Verify the file is a valid Swordigo APK, bundle, ZIP, or stock ARM64 library.".into(),
                            technical: Some(err_text),
                        });
                    }
                }
                cx.notify();
            });
        })
        .detach();
    }
    fn report_for_display(&self, report: &diagnostics::DiagnosticReport) -> diagnostics::DiagnosticReport {
        if self.recovery.redact_paths {
            let exe = self.lib.engine(self.lib.profile().light);
            let roots = [
                (self.lib.assets.as_path(), "<resources>"),
                (self.lib.root.as_path(), "<library>"),
                (exe, "<engine>"),
            ];
            let mut output = diagnostics::redact_report_with_roots(report, &roots);
            output.profile_name = "<profile>".into();
            output
        } else {
            report.clone()
        }
    }
    fn run_verify_assets(&mut self, cx: &mut Context<Self>) {
        if self.busy || self.stop.is_some() {
            return;
        }
        self.busy = true;
        self.message = "Verifying asset integrity…".into();
        let lib = self.lib.clone();
        let checked_path = self.lib.assets.clone();
        cx.spawn(async move |this, cx| {
            let res = cx
                .background_executor()
                .spawn(async move { lib.verify_assets().map_err(|e| e.to_string()) })
                .await;
            let _ = this.update(cx, |s, cx| {
                s.busy = false;
                match res {
                    Ok(msg) => {
                        s.verified_assets = Some((checked_path, msg.clone()));
                        s.message = msg;
                    }
                    Err(err) => {
                        s.verified_assets = None;
                        s.message = format!("Asset verification failed: {err}");
                        s.recovery.open(diagnostics::DiagnosticReport {
                            title: "Asset verification failed".into(),
                            explanation: "One or more registered Swordigo asset files are missing or corrupted.".into(),
                            timestamp: format!("{}", crate::library::stamp()),
                            waygate_version: env!("CARGO_PKG_VERSION").into(),
                            profile_name: s.lib.profile().title.clone(),
                            runtime_label: s.lib.profile().engine_profile().label().into(),
                            checks: vec![diagnostics::DiagnosticCheck {
                                id: "asset-integrity".into(),
                                title: "Asset integrity check".into(),
                                status: diagnostics::CheckStatus::Failed,
                                summary: err.clone(),
                                technical_detail: Some(format!("Registered path: {}", s.lib.assets.display())),
                            }],
                            actions: vec![
                                diagnostics::RecoveryActionDescriptor {
                                    id: "locate_assets".into(),
                                    label: "Locate resources".into(),
                                    description: "Select an extracted Swordigo resources folder.".into(),
                                    primary: true,
                                    destructive: false,
                                },
                                diagnostics::RecoveryActionDescriptor {
                                    id: "force_reimport".into(),
                                    label: "Reimport archive".into(),
                                    description: "Extract assets fresh from an APK or bundle.".into(),
                                    primary: false,
                                    destructive: false,
                                },
                            ],
                            technical_log: err,
                        });
                    }
                }
                cx.notify();
            });
        })
        .detach();
    }
    fn run_locate_assets(&mut self, cx: &mut Context<Self>) {
        let paths = cx.prompt_for_paths(PathPromptOptions {
            files: false,
            directories: true,
            multiple: false,
            prompt: Some("Select extracted Swordigo resources folder".into()),
        });
        cx.spawn(async move |this, cx| {
            let Ok(Ok(Some(list))) = paths.await else {
                return;
            };
            let Some(chosen) = list.into_iter().next() else {
                return;
            };
            let _ = this.update(cx, |s, cx| {
                s.verified_assets = None;
                s.confirm_remove_stale = false;
                s.work(cx, move |lib| {
                    lib.register_assets(&chosen)?;
                    Ok(crate::assets::import_summary(&lib.assets))
                });
            });
        })
        .detach();
    }
    fn handle_recovery_event(&mut self, event: recovery::RecoveryUiEvent, cx: &mut Context<Self>) {
        use recovery::RecoveryUiEvent::*;
        match event {
            Close => self.recovery.close(),
            ToggleDetails => {
                self.recovery.details_expanded = !self.recovery.details_expanded;
            }
            ToggleRedaction => {
                self.recovery.redact_paths = !self.recovery.redact_paths;
                self.recovery.unredacted_confirmed = false;
            }
            CopyReport => {
                if !self.recovery.redact_paths && !self.recovery.unredacted_confirmed {
                    self.recovery.unredacted_confirmed = true;
                    self.recovery.status_note = Some(
                        "Click Copy report again to confirm copying unredacted paths.".into(),
                    );
                } else if let Some(report) = &self.recovery.report {
                    let displayed = self.report_for_display(report);
                    let text = diagnostics::format_report_plain(&displayed, false);
                    cx.write_to_clipboard(ClipboardItem::new_string(text));
                    self.recovery.unredacted_confirmed = false;
                    self.recovery.status_note = Some(if self.recovery.redact_paths {
                        "Redacted diagnostic report copied to clipboard.".into()
                    } else {
                        "Unredacted diagnostic report copied to clipboard.".into()
                    });
                }
            }
            ExportPlain | ExportJson => {
                let is_json = matches!(event, ExportJson);
                if !self.recovery.redact_paths && !self.recovery.unredacted_confirmed {
                    self.recovery.unredacted_confirmed = true;
                    self.recovery.status_note = Some(
                        "Click Export again to confirm saving unredacted paths.".into(),
                    );
                } else if let Some(report) = self.recovery.report.as_ref().map(|r| self.report_for_display(r)) {
                    self.recovery.unredacted_confirmed = false;
                    let suggested = if is_json {
                        "waygate-diagnostics.json"
                    } else {
                        "waygate-diagnostics.txt"
                    };
                    let dir = self.lib.dir();
                    let path_future = cx.prompt_for_new_path(&dir, Some(suggested));
                    cx.spawn(async move |this, cx| {
                        let Ok(Ok(Some(dest))) = path_future.await else {
                            return;
                        };
                        let res = diagnostics::export_report_to_file(&dest, &report, is_json, false);
                        let _ = this.update(cx, |s, cx| {
                            s.recovery.status_note = Some(match res {
                                Ok(()) => format!(
                                    "Exported diagnostic report to {}",
                                    dest.file_name().unwrap_or_default().to_string_lossy()
                                ),
                                Err(err) => format!("Export failed: {err}"),
                            });
                            cx.notify();
                        });
                    })
                    .detach();
                }
            }
            InvokeAction(action_id) => {
                match action_id.as_str() {
                    "open_engine_settings" | "renderer_settings" | "open_asset_settings" => {
                        self.recovery.close();
                        self.page = 6;
                        self.engine_tab = action_id != "open_asset_settings";
                    }
                    "verify_engine" => {
                        self.recovery.close();
                        self.action(CommandUi::VerifyEngine, cx);
                    }
                    "verify_assets" => {
                        self.recovery.close();
                        self.run_verify_assets(cx);
                    }
                    "locate_assets" => {
                        self.recovery.close();
                        self.run_locate_assets(cx);
                    }
                    "force_reimport" => {
                        self.recovery.close();
                        self.action(CommandUi::PickReplacement, cx);
                    }
                    "repair_engine" => {
                        if self.lib.runtimes.external {
                            self.recovery.status_note = Some(
                                "External engines are not repaired by Waygate. Open Engine settings to verify or change it.".into(),
                            );
                        } else {
                            self.recovery.close();
                            self.verified_engine = None;
                            self.work(cx, |lib| lib.reinstall_engine());
                        }
                    }
                    _ => self.recovery.status_note = Some("Unknown recovery action".into()),
                }
            }
        }
        cx.notify();
    }

    /// Save in-app library mutations FIRST so `saved_registration` matches disk before
    /// invalidating caches, bumping `health.revision`, and refreshing from the post-save snapshot.
    fn save_and_invalidate_health(&mut self, cx: &mut Context<Self>) {
        if let Err(e) = self.lib.save() {
            self.message = e.to_string();
        }
        self.verified_engine = None;
        self.engine_version = None;
        self.confirm_remove_stale = false;
        self.health.bump_revision();
        self.refresh_health(cx);
    }
    fn refresh_health(&mut self, cx: &mut Context<Self>) {
        if self.busy || self.stop.is_some() {
            return;
        }
        let Some(req_rev) = self.health.try_begin() else {
            return;
        };
        let selected = self.lib.selected;
        let lib = self.lib.clone();
        cx.spawn(async move |this, cx| {
            let (health, credential_status) = cx
                .background_executor()
                .spawn(async move {
                    let dir=lib.dir();
                    let credential_status=security_policy::credential_state(&dir);
                    (lib.installation_health(),(dir,credential_status))
                })
                .await;
            let _ = this.update(cx, |s, cx| {
                let changed=s.health.current_for(s.lib.selected).is_some_and(|old|
                    old.engine.path!=health.engine.path || old.engine.state!=health.engine.state ||
                    old.engine.size!=health.engine.size || old.engine.modified_ns!=health.engine.modified_ns ||
                    old.companion.state!=health.companion.state || old.companion.size!=health.companion.size ||
                    old.companion.modified_ns!=health.companion.modified_ns);
                let (accepted, run_queued) =
                    s.health.finish(selected, req_rev, s.lib.selected, health);
                if accepted {
                    s.credential_status = Some(credential_status);
                }
                if accepted && changed {
                    s.verified_engine=None;
                    s.engine_version=None;
                }
                if run_queued && !s.busy && s.stop.is_none() {
                    s.refresh_health(cx);
                }
                cx.notify();
            });
        })
        .detach();
    }
    fn reload_library(&mut self, cx: &mut Context<Self>) {
        if self.busy || self.stop.is_some() {
            return;
        }
        self.busy = true;
        self.message = "Reloading library metadata…".into();
        cx.notify();
        cx.spawn(async move |this, cx| {
            let res = cx
                .background_executor()
                .spawn(async move { Library::open().map_err(|e| e.to_string()) })
                .await;
            let _ = this.update(cx, |s, cx| {
                s.busy = false;
                match res {
                    Ok(fresh) => {
                        s.lib = fresh;
                        s.verified_assets = None;
                        s.verified_engine = None;
                        s.engine_version = None;
                        s.confirm_remove_stale = false;
                        s.health.bump_revision();
                        s.message = "Library metadata reloaded".into();
                        s.refresh_health(cx);
                    }
                    Err(err) => {
                        s.message = format!("Could not reload library: {err}");
                    }
                }
                cx.notify();
            });
        })
        .detach();
    }
    fn open_installation_folder(
        &mut self,
        kind: crate::installation_health::FolderKind,
        cx: &mut Context<Self>,
    ) {
        let configured = self.lib.installation_folder(kind);
        let selected = self.lib.selected;
        let req_rev = self.health.revision;
        cx.spawn(async move |this, cx| {
            let resolved = cx
                .background_executor()
                .spawn(async move {
                    if configured.is_dir() {
                        (configured, None, true)
                    } else if let Some(parent) = health_panel::nearest_existing_parent(&configured) {
                        (
                            configured,
                            Some((
                                parent,
                                "Configured folder missing; opened nearest parent (registration preserved).",
                            )),
                            false,
                        )
                    } else {
                        (configured, None, false)
                    }
                })
                .await;
            let _ = this.update(cx, |s, cx| {
                if s.lib.selected != selected || s.health.revision != req_rev {
                    return;
                }
                let (orig, fallback, exists) = resolved;
                if let Some((parent, note)) = fallback {
                    s.message = note.into();
                    cx.reveal_path(&parent);
                } else if exists {
                    cx.reveal_path(&orig);
                } else if orig.as_os_str().is_empty() {
                    s.message = "Folder is not configured.".into();
                } else {
                    s.message = format!("Folder not found: {}", orig.display());
                }
                cx.notify();
            });
        })
        .detach();
    }
    fn start_health_monitor(&mut self, cx: &mut Context<Self>) {
        self.refresh_health(cx);
        cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor()
                    .timer(std::time::Duration::from_secs(4))
                    .await;
                let keep_going = this
                    .update(cx, |s, cx| {
                        if !s.busy && s.stop.is_none() && !s.health.in_flight {
                            s.refresh_health(cx);
                        }
                        true
                    })
                    .unwrap_or(false);
                if !keep_going {
                    break;
                }
            }
        })
        .detach();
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
                            match e {
                                UiSessionEvent::Ended(message) => {
                                    s.stop = None;
                                    if let Some(window) = s.legacy_display_window.take() {
                                        let _ = window.update(cx, |_, window, _| window.remove_window());
                                    }
                                    s.native_warning = None;
                                    s.engine_warning = None;
                                    s.engine_trust_warning=false;
                                    s.elapsed = None;
                                    s.session_policy = None;
                                    s.graphics_report = graphics_compat::last_session(&s.lib.dir().join("engine.log"));
                                    s.message = match message {
                                        Ok(status) => status,
                                        Err(error) if s.lib.profile().engine_profile() == EngineProfile::Legacy => error,
                                        Err(error) => {
                                            let lib = s.lib.clone();
                                            let selected = s.lib.selected;
                                            let req_rev = s.health.revision;
                                            cx.spawn(async move |this, cx| {
                                                let report = cx
                                                    .background_executor()
                                                    .spawn(async move { crate::startup::recovery(&lib, error) })
                                                    .await;
                                                let _ = this.update(cx, |s, cx| {
                                                    if s.lib.selected == selected && s.health.revision == req_rev {
                                                        s.recovery.open(report);
                                                        cx.notify();
                                                    }
                                                });
                                            })
                                            .detach();
                                            "ReCaver session failed".into()
                                        }
                                    };
                                }
                                UiSessionEvent::Status(LaunchStatus::EngineWarning(warning)) => {
                                    s.message = "Waiting for engine compatibility decision".into();
                                    s.engine_trust_warning=false;
                                    s.engine_warning = Some(warning);
                                }
                                UiSessionEvent::Status(LaunchStatus::EngineTrustWarning(warning)) => {
                                    s.message = "Waiting for engine trust decision".into();
                                    s.engine_trust_warning=true;
                                    s.engine_warning=Some(warning);
                                }
                                UiSessionEvent::Status(LaunchStatus::NativeWarning(warning)) => {
                                    s.message = "Waiting for native compatibility decision".into();
                                    s.native_warning = Some(warning);
                                }
                                UiSessionEvent::Status(LaunchStatus::LegacyDisplay(request)) => {
                                    if let Some(send) = s.stop.clone() {
                                        let old = s.legacy_display_window.take();
                                        if let Some(window) = old
                                            && window.update(cx, |_, window, _| window.activate_window()).is_ok()
                                        {
                                            s.legacy_display_window = Some(window);
                                        } else {
                                            match crate::legacy_display::open(cx, send, request.fullscreen,
                                                request.resolution, request.pixel_width, request.pixel_height) {
                                                Ok(handle) => s.legacy_display_window = Some(handle.into()),
                                                Err(error) => s.message = format!("Could not open Legacy display settings: {error}"),
                                            }
                                        }
                                    }
                                }
                                UiSessionEvent::Status(LaunchStatus::SecurityPolicy(policy)) => {
                                    s.session_policy = Some(policy);
                                }
                                UiSessionEvent::Status(LaunchStatus::Message(message)) => {
                                    s.message = if message == "pong" {
                                        "Connected   /   RCSP 1".into()
                                    } else {
                                        message
                                    };
                                }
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
    fn engine_choices(&self, choice: EngineProfile, cx: &mut Context<Self>) -> Div {
        div().flex().flex_wrap().gap_2().children(
            EngineProfile::ALL.into_iter()
                .filter(|engine| *engine != EngineProfile::Legacy || crate::swordfare::available())
                .map(|engine|
                self.button(engine.label(), CommandUi::Engine(engine), engine == choice, cx))
        )
    }

    fn native_warning_overlay(
        &self,
        warning: &NativeModWarning,
        cx: &mut Context<Self>,
    ) -> impl IntoElement {
        let mut list = div()
            .id("native-warning-mod-list")
            .max_h(px(236.))
            .overflow_y_scroll()
            .flex()
            .flex_col()
            .gap_3();
        for item in &warning.mods {
            let name = if item.name.is_empty() {
                &item.id
            } else {
                &item.name
            };
            let effect = match item.action {
                ForeignModAction::SkipMod => "This mod will not run.",
                ForeignModAction::SkipNative => {
                    "Lua and assets will load. Features that require the native library will not work."
                }
            };
            list = list.child(
                div()
                    .flex()
                    .flex_col()
                    .gap_1()
                    .p_3()
                    .rounded(px(10.))
                    .bg(white(0.045))
                    .child(div().text_color(rgb(0xf3ce99)).child(name.clone()))
                    .child(caption(format!("Ships: {}", item.targets.join(", "))))
                    .child(caption(effect)),
            );
        }
        div()
            .absolute()
            .inset_0()
            .occlude()
            .flex()
            .items_center()
            .justify_center()
            .bg(gpui::black().opacity(0.75))
            .child(
                div()
                    .flex()
                    .flex_col()
                    .gap_4()
                    .id("native-warning-dialog")
                    .w_full().max_w(px(560.)).max_h(relative(0.95)).overflow_y_scroll()
                    .p_4()
                    .rounded(px(16.))
                    .border_1()
                    .border_color(rgb(0x7c6140))
                    .bg(rgb(0x181a2a))
                    .shadow_lg()
                    .child(
                        div()
                            .text_xl()
                            .font_weight(FontWeight::SEMIBOLD)
                            .child("Native mod libraries unavailable"),
                    )
                    .child(caption(format!(
                        "This ReCaver build needs {}. Ask the mod author for a compatible build.",
                        warning.host
                    )))
                    .child(list)
                    .child(caption("Continuing applies to this session only."))
                    .child(
                        div()
                            .flex()
                            .justify_end()
                            .flex_wrap()
                            .gap_3()
                            .child(self.button("Exit", CommandUi::NativeDecision(false), false, cx))
                            .child(self.button(
                                "Continue",
                                CommandUi::NativeDecision(true),
                                true,
                                cx,
                            )),
                    ),
            )
    }
    fn art(&self, path: Option<&PathBuf>, original: bool, side: f32) -> Div {
        let frame = div()
            .size(px(side))
            .relative()
            .rounded_lg()
            .overflow_hidden()
            .border_1()
            .border_color(white(0.14))
            .flex_none();
        if let Some(p) = path {
            frame.child(img(p.clone()).size_full().object_fit(ObjectFit::Cover))
        } else if original {
            frame.child(
                img(self.swordigo_icon.clone())
                    .size_full()
                    .object_fit(ObjectFit::Cover),
            )
        } else {
            frame
                .flex()
                .items_center()
                .justify_center()
                .bg(linear_gradient(
                    145.,
                    linear_color_stop(rgb(0x33304e), 0.),
                    linear_color_stop(rgb(0x191c31), 1.),
                ))
                .child(
                    svg()
                        .path("waygate/mod.svg")
                        .size(px(side * 0.63))
                        .text_color(rgb(0xd1c3f8)),
                )
        }
    }

    fn titlebar(&self, cx: &mut Context<Self>) -> Div {
        div()
            .flex()
            .h(px(47.))
            .flex_none()
            .items_center()
            .border_b_1()
            .border_color(white(0.08))
            .bg(rgba(0x101221e8))
            .child(
                div()
                    .id("title-drag")
                    .flex_1()
                    .h_full()
                    .flex()
                    .items_center()
                    .gap_2()
                    .pl(px(18.))
                    .on_mouse_down(MouseButton::Left, |e, w, _| {
                        if e.click_count == 1 {
                            w.start_window_move();
                        }
                    })
                    .child(img(self.launcher_icon.clone()).size(px(26.)).flex_none())
                    .child(
                        div()
                            .text_size(px(14.))
                            .font_weight(FontWeight::SEMIBOLD)
                            .child(desktop::NAME),
                    ),
            )
            .child(
                self.button("Settings", CommandUi::Page(6), self.page == 6, cx)
                    .h(px(30.))
                    .mr_4(),
            )
            .child(window_control(
                "minimize",
                "Minimize",
                icon("minus-sign", 16., white(0.80)),
                Some(false),
            ))
            .child(window_control(
                "maximize",
                "Fixed-size window",
                svg()
                    .path("waygate/maximize.svg")
                    .size(px(15.))
                    .text_color(white(0.26)),
                None,
            ))
            .child(window_control(
                "close",
                "Close",
                icon("cancel-01", 17., white(0.88)),
                Some(true),
            ))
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
            SelectEngine(i) => format!("external-{i}"),
            Install(i) => format!("install{i}"),
            Details(i) => format!("details{i}"),
            LaunchProfile(i) => format!("launch{i}"),
            Toggle(i) => format!("mod{i}"),
            Restore(p) | Add(p) => p.display().to_string(),
            Native(change) => format!("engine-{change:?}"),
            _ => format!("{:?}-{label}", std::mem::discriminant(&op)),
        });
        let glyph = match op {
            Play => Some(if self.stop.is_some() { "stop" } else { "play" }),
            Folder => Some("folder-01"),
            Duplicate => Some("copy-01"),
            Pick(false) => Some("plus-sign"),
            Pick(true) => Some("folder-01"),
            Page(6) => Some("sliders-horizontal"),
            RegisterDesktop => Some("computer"),
            Backup => Some("download-04"),
            _ => None,
        };
        let hint = if label.is_empty() {
            match op {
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
        let disabled = self.stop.is_some()
            && matches!(
                op,
                Native(_) | SwordfareResolution(_) | LegacyPresentation(_) | LegacyEdgeSmoothing(_) | Budget(_) | GpuTrace(_) | SecurityProfile(_) | DiagnosticsHud(_) | DiagnosticsCollision(_) | DiagnosticsWorldOnly(_) | DeveloperTerminal(_) | PasteDeveloperCredential | RemoveDeveloperCredential | WindowMode(_) | Engine(_) | RegisterLegacy | DeleteProfile
            );
        let base = div()
            .id(id)
            .flex()
            .flex_none()
            .items_center()
            .justify_center()
            .gap_2()
            .when(!disabled, |d| d.cursor_pointer())
            .when(disabled, |d| d.opacity(0.48))
            .text_sm()
            .font_weight(FontWeight::MEDIUM)
            .rounded(px(11.))
            .h(px(38.))
            .px_3()
            .border_1()
            .border_color(white(if active { 0.32 } else { 0.10 }))
            .bg(white(if active { 0.15 } else { 0.065 }))
            .text_color(white(0.91))
            .when(!play && !disabled, |d| {
                d.hover(|s| s.bg(white(0.18)).border_color(white(0.32)))
            });
        let base = if play {
            base.h(px(48.))
                .w(px(164.))
                .rounded(px(10.))
                .text_lg()
                .font_weight(FontWeight::SEMIBOLD)
                .border_color(rgb(0xf3cf95))
                .bg(linear_gradient(
                    135.,
                    linear_color_stop(rgb(0xf3cb91), 0.),
                    linear_color_stop(rgb(0xd99f62), 1.),
                ))
                .text_color(rgb(0x251627))
                .hover(|d| d.bg(rgb(0xffda9e)))
        } else {
            base
        };
        base.when_some(hint, |d, text| {
            d.tooltip(move |_, cx| cx.new(|_| Hint(text.into())).into())
        })
        .when_some(glyph, |d, g| {
            d.child(icon(
                g,
                if play { 20. } else { 17. },
                if play {
                    Hsla::from(rgb(0x251627))
                } else {
                    white(0.94)
                },
            ))
        })
        .when(!label.is_empty(), |d| d.child(label))
        .on_click(cx.listener(move |s, _, w, cx| {
            if disabled {
                return;
            }
            s.action(op.clone(), cx);
            if matches!(op, Motion) {
                s.scene.update(cx, |d, cx| {
                    d.set_motion(!s.lib.reduce_motion && w.is_window_active());
                    cx.notify();
                });
            }
            cx.notify()
        }))
    }
}
fn window_control(
    id: &'static str,
    hint: &'static str,
    glyph: Svg,
    close: Option<bool>,
) -> Stateful<Div> {
    div()
        .id(id)
        .w(px(44.))
        .h_full()
        .flex()
        .items_center()
        .justify_center()
        .tooltip(move |_, cx| cx.new(|_| Hint(hint.into())).into())
        .child(glyph)
        .when_some(close, |d, close| {
            d.cursor_pointer()
                .hover(move |d| {
                    if close {
                        d.bg(rgb(0xa33846))
                    } else {
                        d.bg(white(0.12))
                    }
                })
                .on_click(move |_, window, _| {
                    if close {
                        window.remove_window();
                    } else {
                        window.minimize_window();
                    }
                })
        })
}

fn section(title: &'static str, description: &'static str) -> Div {
    div()
        .pt_5()
        .pb_2()
        .child(
            div()
                .text_lg()
                .font_weight(FontWeight::SEMIBOLD)
                .child(title),
        )
        .child(
            div()
                .mt_1()
                .text_sm()
                .text_color(white(0.67))
                .child(description),
        )
}

fn caption(s: impl Into<SharedString>) -> Div {
    div()
        .min_w_0()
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
        let glass = !l.solid_panels;
        let size = window.viewport_size();
        if glass && self.frost_size != Some(size) {
            Dusk::frost(size);
            self.frost_size = Some(size);
        }
        let compact = window.viewport_size().width < px(850.);
        let active = p
            .mods
            .iter()
            .enumerate()
            .filter(|(i, _)| !p.disabled.contains(i))
            .count();
        let health_snap = self.health.current_for(l.selected);
        let resources = health_snap.is_some_and(|h| {
            h.startup_scene.state == crate::installation_health::HealthState::Present
        });
        let choice = p.engine_profile();
        let swordfare = !choice.uses_recaver_settings();
        let engine = health_snap.is_some_and(|h| {
            matches!(
                h.engine.state,
                crate::installation_health::HealthState::Present
                    | crate::installation_health::HealthState::Unverified
            )
        });
        let runtime = choice.label();
        let settings = l.engine_settings();
        let renderer = settings.renderer(p.light);
        let mut look = horizon_theme::glass::Glass::default_look();
        look.tint = 0.055;
        glass::set_look(horizon::steady_plates(look, 0x141625));
        glass::begin_build(window);
        glass::set_plain(!glass, Some(0x33374a));
        let height = f32::from(window.viewport_size().height);
        let mut rail = glass::plate(14.)
            .w(px(68.))
            .flex_none()
            .flex()
            .flex_col()
            .items_center()
            .p(px(10.))
            .gap_3()
            .child(
                self.button("", Pick(false), false, cx)
                    .w(px(46.))
                    .h(px(37.))
                    .border_color(white(0.14)),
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
                    .size(px(46.))
                    .rounded(px(10.))
                    .cursor_pointer()
                    .border_1()
                    .border_color(if selected {
                        Hsla::from(rgba(0xf5ca8ba8))
                    } else {
                        white(0.08)
                    })
                    .bg(if selected {
                        Hsla::from(rgba(0xd5a35a30))
                    } else {
                        white(0.04)
                    })
                    .hover(|d| d.bg(white(0.16)))
                    .child(self.art(item.artwork.as_ref(), item.mods.is_empty(), 34.))
                    .on_click(cx.listener(move |s, _, _, cx| {
                        s.action(Profile(i), cx);
                        cx.notify()
                    })),
            );
        }
        rail = rail.child(list).child(caption(env!("CARGO_PKG_VERSION")));
        let mut nav = div().flex().items_center().gap_1().h(px(37.));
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
                    .id(("nav", i))
                    .h_full()
                    .flex()
                    .items_center()
                    .gap_2()
                    .px_3()
                    .rounded(px(8.))
                    .text_sm()
                    .font_weight(FontWeight::MEDIUM)
                    .text_color(white(if on { 0.98 } else { 0.74 }))
                    .cursor_pointer()
                    .when(on, |d| d.bg(rgba(0xdab08024)))
                    .hover(|d| d.bg(white(0.12)).text_color(white(1.)))
                    .child(icon(
                        glyph,
                        15.,
                        if on {
                            Hsla::from(rgb(0xf3ce99))
                        } else {
                            white(0.62)
                        },
                    ))
                    .child(name)
                    .on_click(cx.listener(move |s, _, w, cx| {
                        if matches!(i, 4 | 5) {
                            s.focus.focus(w, cx);
                        }
                        s.action(Page(i), cx);
                        cx.notify();
                    })),
            );
        }
        let mut page = div().px(px(22.)).pb(px(19.)).flex().flex_col();
        match self.page {
            0 if swordfare => {
                page = page
                    .child(section("Launch instance", "Switch engines without creating a different instance."))
                    .child(self.engine_choices(choice, cx))
                    .child(row("Runtime", "Legacy · Original Swordigo 1.4.13"))
                    .child(row("Save data", "Uses this instance’s existing saves. Back up before playing."));
            }
            1 if swordfare => {
                page = page.child(section("Mods", "Legacy uses this instance’s enabled Kiwi resources, music and Android ARM64 libraries. Desktop-only mods need ReCaver."));
            }
            6 if self.engine_tab && swordfare && !crate::swordfare::available() => {
                page = page
                    .child(section("Engine", "Choose the runtime for this instance."))
                    .child(self.engine_choices(choice, cx))
                    .child(caption(crate::swordfare::unavailable_message()));
            }
            6 if self.engine_tab && swordfare => {
                let resolution = p.legacy_resolution();
                let presentation = p.legacy_presentation();
                page = page
                    .child(section("Engine", "Choose the runtime for this instance."))
                    .child(self.engine_choices(choice, cx))
                    .child(row("Runtime", "Swordigo 1.4.13 · Android AArch64 · Dynarmic JIT"))
                    .child(row("Graphics", "Desktop OpenGL fixed-function · stock GLES commands"))
                    .child(row("Display mode", "F11 switches mode; F4 opens a Waygate settings window.")
                        .child(self.button("Windowed", LegacyPresentation(Presentation::Windowed),
                            presentation == Presentation::Windowed, cx))
                        .child(self.button("Fullscreen", LegacyPresentation(Presentation::Fullscreen),
                            presentation == Presentation::Fullscreen, cx)))
                    .child(row("Edge smoothing", "Optional native framebuffer MSAA. Stock lighting is unchanged.")
                        .child(self.button("Stock", LegacyEdgeSmoothing(false), !p.legacy_edge_smoothing, cx))
                        .child(self.button("4× MSAA", LegacyEdgeSmoothing(true), p.legacy_edge_smoothing, cx)))
                    .child(row("Game assets", "Uses Waygate’s shared resources. No second import."))
                    .child(row("Original ARM64 engine", if l.legacy_engine().is_some() {
                        "Ready"
                    } else { "Not configured" }).child(
                        self.button(if l.legacy_engine().is_some() { "Change" } else { "Add engine library" },
                            RegisterLegacy, false, cx)))
                    .child(section("Window size", "Auto fits the display. Fullscreen uses the display’s current resolution."))
                    .child(div().flex().flex_wrap().gap_2().children(
                        [
                            ("Auto", Resolution::Auto),
                            ("Compact · 640 × 360", Resolution::Compact),
                            ("Default · 960 × 540", Resolution::Default),
                            ("Sharp · 1280 × 720", Resolution::Sharp),
                        ].into_iter().map(|(label, size)|
                            self.button(label, SwordfareResolution(size), resolution == size, cx)),
                    ));
            }
            0 => {
                page = page
                    .child(section(
                        "Launch instance",
                        "Switch engines without creating a different instance.",
                    ))
                    .child(self.engine_choices(choice, cx))
                    .child(if resources {
                        row("Game assets", "Swordigo resources linked").child(self.button(
                            "Open profile",
                            Folder,
                            false,
                            cx,
                        ))
                    } else {
                        div()
                            .flex()
                            .flex_col()
                            .gap_2()
                            .child(section(
                                "Add Swordigo assets",
                                "Use your own APK, APKM, XAPK, APKS or extracted game directory.",
                            ))
                            .child(self.button(
                                "Import Swordigo APK — Recommended",
                                Pick(false),
                                true,
                                cx,
                            ))
                            .child(self.button(
                                "Select existing assets directory",
                                Pick(true),
                                false,
                                cx,
                            ))
                    })
                    .child(row(
                        "Runtime",
                        if engine {
                            format!("{runtime} · {}", renderer.label())
                        } else {
                            "Selected engine not found".into()
                        },
                    ));
            }
            6 if self.engine_tab => {
                let label = if self.stop.is_some() {
                    "Stop the game to edit here. Use the in-game settings for supported live changes."
                } else {
                    "Saved to the selected profile. Changes apply on the next game launch."
                };
                page = page.child(section("Engine & display", label)).child(
                    row(
                        "Runtime",
                        if engine {
                            "Runtime located"
                        } else {
                            "Import the selected executable"
                        },
                    )
                    .child(self.engine_choices(choice, cx)),
                );
                let active_path = l.engine(p.light);
                let active_reg = l
                    .runtimes
                    .registered
                    .iter()
                    .find(|e| e.path == active_path);
                let engine_is_verified = self.verified_engine.as_deref() == Some(active_path);
                let active_version = self
                    .engine_version
                    .as_ref()
                    .filter(|(p, _)| p.as_path() == active_path)
                    .and_then(|(_, v)| v.clone());
                let health_info = engine_panel::inspect_engine_from_health(
                    runtime,
                    active_path,
                    !l.runtimes.external,
                    active_version,
                    active_reg.map(|e| e.sha256.as_str()),
                    active_reg
                        .map(|e| e.platform.as_str())
                        .unwrap_or(env!("WAYGATE_TARGET")),
                    engine_is_verified,
                    health_snap.map(|h| h.engine.state),
                );
                let health_entity = cx.entity().clone();
                let health_idle = !self.busy && self.stop.is_none();
                let health_managed = !l.runtimes.external;
                let health_in_flight = self.health.in_flight;
                page = page.child(health_panel::render_installation_health(
                    self.health.current_for(l.selected),
                    health_idle,
                    health_managed,
                    health_in_flight,
                    move |action, _, cx| {
                        let _ = health_entity.update(cx, |s, cx| {
                            use health_panel::HealthPanelAction::*;
                            match action {
                                Refresh => s.refresh_health(cx),
                                ReloadLibrary => s.reload_library(cx),
                                VerifyAssets => s.run_verify_assets(cx),
                                VerifyEngine => s.action(CommandUi::VerifyEngine, cx),
                                LocateAssets => s.run_locate_assets(cx),
                                RepairEngine => {
                                    if !s.lib.runtimes.external {
                                        s.verified_engine = None;
                                        s.engine_version = None;
                                        s.work(cx, |lib| lib.reinstall_engine());
                                    }
                                }
                                ReimportAssets => s.action(CommandUi::Pick(false), cx),
                                OpenFolder(kind) => s.open_installation_folder(kind, cx),
                            }
                            cx.notify();
                        });
                    },
                ));
                let handle_entity = cx.entity().clone();
                let managed_mode = !l.runtimes.external;
                let engine_actions_idle = !self.busy && self.stop.is_none();
                page = page.child(engine_panel::render_engine_health_card(
                    &health_info,
                    engine_actions_idle && engine,
                    engine_actions_idle && managed_mode,
                    move |action, _, cx| {
                        let _ = handle_entity.update(cx, |s, cx| {
                            if s.busy || s.stop.is_some() {
                                return;
                            }
                            match action {
                                engine_panel::EnginePanelAction::OpenDirectory(_) => {
                                    s.open_installation_folder(
                                        crate::installation_health::FolderKind::Engine,
                                        cx,
                                    );
                                }
                                engine_panel::EnginePanelAction::VerifyInstallation => {
                                    s.action(CommandUi::VerifyEngine, cx);
                                }
                                engine_panel::EnginePanelAction::RepairOrReinstall => {
                                    s.work(cx, |lib| lib.reinstall_engine());
                                }
                            }
                            cx.notify();
                        });
                    },
                ));
                page = page.child(
                    row("Engine management", l.engine(p.light).display().to_string())
                        .child(self.button("Managed", External(false), !l.runtimes.external, cx))
                        .child(self.button("External", External(true), l.runtimes.external, cx)),
                );
                page = page
                    .child(
                        row(
                            "Update channel",
                            format!(
                                "Waygate {} · build {} · #{}",
                                env!("CARGO_PKG_VERSION"),
                                env!("WAYGATE_BUILD"),
                                env!("WAYGATE_ABSOLUTE")
                            ),
                        )
                        .child(self.button("Stable", Beta(false), !l.beta, cx))
                        .child(self.button("Beta", Beta(true), l.beta, cx)),
                    )
                    .child(
                        row("Launcher", "Close Waygate after staging the update.")
                            .child(self.button("Update Waygate", Update(true), false, cx)),
                    );
                if !l.runtimes.external {
                    page = page.child(
                        row("Managed engine", "Checks on first launch of each edition.")
                            .child(self.button(
                                if engine {
                                    "Update engine"
                                } else {
                                    "Install engine"
                                },
                                Update(false),
                                false,
                                cx,
                            ))
                            .child(self.button(
                                "Install local copy",
                                RegisterEngine(true),
                                false,
                                cx,
                            )),
                    );
                }
                if l.runtimes.external {
                    page = page.child(
                        row(
                            "External engines",
                            "Select an executable. Capability detection is advisory.",
                        )
                        .child(self.button(
                            "Register engine",
                            RegisterEngine(false),
                            false,
                            cx,
                        )),
                    );
                    for (i, e) in l.runtimes.registered.iter().enumerate() {
                        page = page.child(
                            row(
                                e.path.display().to_string(),
                                format!(
                                    "{} · {} · {}",
                                    if e.light { "Light" } else { "Nightly" },
                                    e.platform,
                                    e.sha256.chars().take(12).collect::<String>()
                                ),
                            )
                            .when_some(e.detection_warning.as_ref(), |r, warning| {
                                r.child(caption(recovery::readable_text(warning)).max_w(px(260.)))
                            })
                            .child(self.button(
                                "Use",
                                SelectEngine(i),
                                l.engine(p.light) == e.path,
                                cx,
                            )),
                        );
                    }
                }
                if p.light {
                    page = page.child(row(
                        "Renderer",
                        "Light uses OpenGL 1 (Legacy). Switch to Nightly for Vulkan.",
                    ));
                } else {
                    page = page.child(
                        row(
                            "Renderer",
                            "Vulkan is the default. Choose OpenGL 1 for legacy hardware.",
                        )
                        .children(settings.renderers(p.light).map(|r| {
                            self.button(r.label(), Native(Change::Renderer(r)), r == renderer, cx)
                        })),
                    );
                    page = page.child(
                        row(
                            "Use deprecated rendering backends",
                            "Show OpenGL 3.3 for compatibility.",
                        )
                        .child(self.button(
                            if settings.deprecated { "On" } else { "Off" },
                            Native(Change::Deprecated(!settings.deprecated)),
                            settings.deprecated,
                            cx,
                        )),
                    );
                }
                if let Some(report) = &self.graphics_report {
                    page = page.child(graphics_compat::render_graphics_compat(report, renderer));
                } else {
                    page = page.child(caption(
                        "Launch a game to record first-frame and graphics information. Untested renderers remain available for manual selection.",
                    ));
                }
                page = page.child(
                    row("Window mode", "How the game window opens on desktop.").children(
                        engine_settings::WindowMode::ALL.iter().map(|&mode| {
                            self.button(
                                mode.label(),
                                WindowMode(mode),
                                mode == p.launch_options.window,
                                cx,
                            )
                        }),
                    ),
                );
                if renderer == Renderer::Vulkan {
                    let pv = settings.vulkan == VulkanPreset::ProVanilla;
                    let choices = VulkanPreset::ALL
                        .iter()
                        .copied()
                        .filter(|q| *q != VulkanPreset::Auto);
                    page = page
                        .child(section(
                            "Vulkan graphics",
                            "Quality presets are separate from adaptive performance.",
                        ))
                        .child(
                            row(
                                "Quality preset",
                                if settings.vulkan == VulkanPreset::Auto {
                                    "The engine maps legacy Auto to Balanced on desktop."
                                } else {
                                    "Select the starting shader and quality tier."
                                },
                            )
                            .children(choices.map(|q| {
                                self.button(
                                    q.label(),
                                    Native(Change::Vulkan(q)),
                                    q == settings.vulkan
                                        || q == VulkanPreset::Balanced
                                            && settings.vulkan == VulkanPreset::Auto,
                                    cx,
                                )
                            })),
                        );
                    if !pv {
                        let perf = settings.performance;
                        page = page
                            .child(
                                row(
                                    "Render resolution cap",
                                    "Limits internal world resolution; the HUD stays native.",
                                )
                                .child(self.button(
                                    perf.cap_label(),
                                    Native(Change::Performance(engine_settings::Performance {
                                        mode: perf.cycle_cap(),
                                        ..perf
                                    })),
                                    false,
                                    cx,
                                )),
                            )
                            .child(
                                row(
                                    "Adaptive quality",
                                    "Adjusts quality and world resolution within the cap.",
                                )
                                .child(self.button(
                                    if perf.adaptive { "On" } else { "Off" },
                                    Native(Change::Performance(engine_settings::Performance {
                                        adaptive: !perf.adaptive,
                                        ..perf
                                    })),
                                    perf.adaptive,
                                    cx,
                                )),
                            );
                        if perf.adaptive {
                            page = page.child(
                                row(
                                    "GPU budget target",
                                    "Target for adaptive quality. This does not limit frame rate.",
                                )
                                .children(
                                    engine_settings::BUDGETS.iter().map(|&fps| {
                                        self.button(
                                            format!("{fps} FPS"),
                                            Budget(fps),
                                            fps == p.launch_options.target(),
                                            cx,
                                        )
                                    }),
                                ),
                            );
                        }
                    }
                    page = page.child(
                        row(
                            "GPU timing samples",
                            "Writes periodic Vulkan performance measurements to the session log.",
                        )
                        .child(self.button(
                            if p.launch_options.trace { "On" } else { "Off" },
                            GpuTrace(!p.launch_options.trace),
                            p.launch_options.trace,
                            cx,
                        )),
                    );
                } else if renderer == Renderer::Gl3 {
                    page = page
                        .child(section(
                            "OpenGL 3.3 (Deprecated)",
                            "Uses ReCaver's native programmable renderer presets.",
                        ))
                        .child(
                            row(
                                "Quality preset",
                                "Select the OpenGL 3.3 shader and quality tier.",
                            )
                            .children(GlPreset::ALL.iter().map(|&q| {
                                self.button(q.label(), Native(Change::Gl(q)), q == settings.gl, cx)
                            })),
                        );
                }
                if (renderer == Renderer::Vulkan && settings.vulkan == VulkanPreset::ProVanilla)
                    || (renderer == Renderer::Gl3 && settings.gl == GlPreset::ProVanilla)
                {
                    page = page.child(
                        row(
                            "Pro Vanilla MSAA",
                            "Multisample antialiasing for the Pro Vanilla preset.",
                        )
                        .child(self.button(
                            if settings.msaa { "On" } else { "Off" },
                            Native(Change::Msaa(!settings.msaa)),
                            settings.msaa,
                            cx,
                        )),
                    );
                }
                page = page
                    .child(section("Gameplay", "Options shared with ReLaunch."))
                    .child(
                        row(
                            "Original pause menu",
                            "Use the Swordigo-style pause menu instead of the ReCaver menu.",
                        )
                        .child(self.button(
                            if settings.original_pause { "On" } else { "Off" },
                            Native(Change::OriginalPause(!settings.original_pause)),
                            settings.original_pause,
                            cx,
                        )),
                    )
                    .child(section(
                        "AEGIS security policy",
                        "These are requests, not authority. ReCaver independently authenticates Developer Mode.",
                    ))
                    .child(
                        div().flex().flex_wrap().gap_2()
                            .children([RequestedProfile::Protected, RequestedProfile::Explicit, RequestedProfile::Developer].map(|mode| {
                                self.button(mode.label(), SecurityProfile(mode), p.launch_options.security.profile == mode, cx)
                            })),
                    )
                    .child(caption("Protected is the default. Diagnostics permits selected read-only views; Developer needs a signed credential. Older engines may lack AEGIS and cannot be represented as protected."))
                    .when(p.launch_options.security.profile == RequestedProfile::Explicit, |d| {
                        let security = p.launch_options.security;
                        d.child(row("FPS, HUD & rendering statistics", "Allow both original and modern read-only diagnostic overlays.")
                            .child(self.button(if security.hud { "On" } else { "Off" }, DiagnosticsHud(!security.hud), security.hud, cx)))
                        .child(row("Collision visualization", "May reveal otherwise hidden gameplay information.")
                            .child(self.button(if security.collision { "On" } else { "Off" }, DiagnosticsCollision(!security.collision), security.collision, cx)))
                        .child(row("World-only visualization", "May reveal information hidden by ordinary overlays.")
                            .child(self.button(if security.world_only { "On" } else { "Off" }, DiagnosticsWorldOnly(!security.world_only), security.world_only, cx)))
                    })
                    .child(caption(self.credential_status.as_ref().filter(|(dir,_)|dir == &l.dir())
                        .map(|(_,status)|status.label()).unwrap_or("Checking credential status…")))
                    .child(div().flex().flex_wrap().gap_2()
                        .child(self.button("Paste signed credential", PasteDeveloperCredential, false, cx))
                        .child(self.button("Remove credential", RemoveDeveloperCredential, false, cx)))
                    .child(caption("Paste uses the clipboard without displaying the credential. Clear clipboard history if necessary. Changes take effect only on restart."))
                    .when(p.launch_options.security.profile == RequestedProfile::Developer, |d| {
                        let on = p.launch_options.security.terminal_listen;
                        d.child(row("Developer terminal listener", "Separate loopback listener request; authentication and restrictions remain native.")
                            .child(self.button(if on { "On" } else { "Off" }, DeveloperTerminal(!on), on, cx)))
                    })
                    .when_some(self.session_policy, |d, policy| d.child(caption(policy.label())));

            }
            6 => {
                page = page
                    .child(section(
                        "Appearance",
                        "Customize the launcher without changing the game.",
                    ))
                    .child(
                        row(
                            "Frosted glass",
                            "Blur behind panels. The artwork stays visible in either mode.",
                        )
                        .child(self.button(
                            if glass { "On" } else { "Off" },
                            Glass,
                            glass,
                            cx,
                        )),
                    )
                    .child(
                        row(
                            "Background animation",
                            "Sword sparks and fireflies. Turn off to keep a still scene.",
                        )
                        .child(self.button(
                            if l.reduce_motion { "Off" } else { "On" },
                            Motion,
                            !l.reduce_motion,
                            cx,
                        )),
                    )
                    .child(
                        row(
                            "Desktop shortcut",
                            format!("Find Waygate in your {}.", desktop::menu()),
                        )
                        .child(self.button(
                            format!("Add to {}", desktop::menu()),
                            RegisterDesktop,
                            false,
                            cx,
                        )),
                    )
                    .child(section(
                        "Files",
                        "Link shared assets or add a profile from a local file.",
                    ))
                    .child(
                        row(
                            "Import",
                            "Choose an APK, ZIP, runtime executable, or trusted mod folder.",
                        )
                        .child(self.button("Import file", Pick(false), false, cx))
                        .child(self.button(
                            "Import folder",
                            Pick(true),
                            false,
                            cx,
                        )),
                    );
                let verified_detail = self
                    .verified_assets
                    .as_ref()
                    .filter(|(p, _)| *p == l.assets)
                    .map(|(_, msg)| msg.as_str());
                let asset_rows = asset_manager::describe_assets_from_health(
                    &l.assets,
                    health_snap,
                    verified_detail,
                );
                let asset_idle = !self.busy && self.stop.is_none();
                let asset_missing = health_snap.is_some_and(|h| {
                    h.assets.state == crate::installation_health::HealthState::Missing
                });
                let asset_caps = asset_manager::AssetBackendCapabilities {
                    can_verify: asset_idle && !l.assets.as_os_str().is_empty(),
                    can_repair_registration: asset_idle,
                    can_force_reimport: asset_idle,
                    can_reregister_extracted: asset_idle,
                    can_locate_manually: asset_idle,
                    can_remove_stale: asset_idle && !l.assets.as_os_str().is_empty() && asset_missing,
                    can_replace_existing: asset_idle,
                };
                let asset_entity = cx.entity().clone();
                let confirm_rm = self.confirm_remove_stale;
                page = page.child(asset_manager::render_asset_manager(
                    &asset_rows,
                    asset_caps,
                    confirm_rm,
                    move |action, _, cx| {
                        let _ = asset_entity.update(cx, |s, cx| {
                            if s.busy || s.stop.is_some() {
                                return;
                            }
                            match action {
                                asset_manager::AssetAction::OpenDirectory(_) => {
                                    s.open_installation_folder(
                                        crate::installation_health::FolderKind::Assets,
                                        cx,
                                    );
                                }
                                asset_manager::AssetAction::VerifyAssets => {
                                    s.confirm_remove_stale = false;
                                    s.run_verify_assets(cx);
                                }
                                asset_manager::AssetAction::RepairRegistration
                                | asset_manager::AssetAction::ReRegisterExtracted
                                | asset_manager::AssetAction::LocateManually => {
                                    s.confirm_remove_stale = false;
                                    s.run_locate_assets(cx);
                                }
                                asset_manager::AssetAction::RemoveStale(_) => {
                                    if !s.confirm_remove_stale {
                                        s.confirm_remove_stale = true;
                                        s.message = "Click 'Confirm forget' to remove the missing asset registration (no files are deleted).".into();
                                    } else {
                                        s.confirm_remove_stale = false;
                                        s.verified_assets = None;
                                        s.work(cx, |lib| {
                                            lib.remove_stale_assets()?;
                                            Ok("Stale asset registration removed")
                                        });
                                    }
                                }
                                asset_manager::AssetAction::ForceReimport
                                | asset_manager::AssetAction::ReplaceExisting => {
                                    s.confirm_remove_stale = false;
                                    s.verified_assets = None;
                                    s.action(CommandUi::PickReplacement, cx);
                                }
                            }
                            cx.notify();
                        });
                    },
                ));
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
                if l.profiles.len() > 1 {
                    page = page.child(row("Waygate profile", "Remove this instance and keep a recoverable copy of its files.")
                        .child(self.button("Delete profile", DeleteProfile, false, cx)));
                }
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
                        .child(self.art(e.art.as_ref(), false, 44.))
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
                        .child(self.art(profile.artwork.as_ref(), profile.mods.is_empty(), 48.))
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
                                    if profile.engine_profile() == EngineProfile::Legacy {
                                        "Legacy · Original engine"
                                    } else if profile.mods.is_empty() {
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
                    if profile.engine_profile() == EngineProfile::Legacy || profile.blocked_reason().is_none() {
                        card = card.child(self.button("Play", LaunchProfile(i), false, cx))
                    }
                    page = page.child(card);
                    if let Some(reason) = profile.blocked_reason() {
                        page = page.child(caption(reason.to_owned()).text_color(rgb(0xffce92)))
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
                        .child(self.button("Copy redacted", CopyLog, false, cx))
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
            .h(px(40.))
            .child(nav)
            .when(matches!(self.page, 4 | 5) && !compact, |d| {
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
            .when(!compact && self.page != 6, |d| {
                d.child(
                    self.button("Import file", Pick(false), false, cx)
                        .h(px(32.)),
                )
                .child(
                    self.button("Import folder", Pick(true), false, cx)
                        .h(px(32.)),
                )
            });
        let mut hero = div()
            .flex()
            .flex_col()
            .justify_center()
            .flex_none()
            .h(px((height * 0.42).clamp(240., 320.)))
            .gap_3()
            .child(
                div()
                    .text_xs()
                    .font_weight(FontWeight::SEMIBOLD)
                    .text_color(rgb(0xf0c695))
                    .child("W A Y G A T E   /   A C T I V E   P R O F I L E"),
            )
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap_4()
                    .child(self.art(p.artwork.as_ref(), p.mods.is_empty(), 60.))
                    .child(
                        div()
                            .font_family(horizon_theme::glass::DISPLAY_FONT)
                            .text_size(px(if compact { 28. } else { 42. }))
                            .line_height(px(53.))
                            .max_w(px(if compact { 280. } else { 450. }))
                            .font_weight(FontWeight::SEMIBOLD)
                            .truncate()
                            .child(p.title.clone()),
                    ),
            )
            .child(
                div().flex().child(
                    div()
                        .rounded_lg()
                        .bg(rgba(0x121725a8))
                        .border_1()
                        .border_color(white(0.10))
                        .px_3()
                        .py_1()
                        .text_sm()
                        .text_color(white(0.84))
                        .child(format!(
                            "Profile {:02}   ·   {}   ·   {runtime}   ·   {}",
                            l.selected + 1,
                            if swordfare || active == 0 {
                                "Vanilla".to_owned()
                            } else {
                                format!("{active} mod{}", if active == 1 { "" } else { "s" })
                            },
                            if swordfare && l.legacy_engine().is_none() {
                                "Add engine library"
                            } else if resources {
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
                    .when(swordfare || p.blocked_reason().is_none() || active == 0, |d| {
                        d.child(self.button(
                            if self.stop.is_some() {
                                "Stop game"
                            } else {
                                match choice {
                                    EngineProfile::Nightly => "Play · Nightly",
                                    EngineProfile::Light => "Play · Light",
                                    EngineProfile::Legacy => "Play · Legacy",
                                }
                            },
                            Play,
                            true,
                            cx,
                        ))
                    })
                    .when(!swordfare && p.blocked_reason().is_some() && active > 0, |d| {
                        d.child(self.button("Desktop port required", Page(5), false, cx))
                    })
                    .child(
                        self.button("", Folder, false, cx)
                            .size(px(48.))
                            .rounded(px(10.)),
                    )
                    .when(true, |d| {
                        d.child(
                            self.button("", Duplicate, false, cx)
                                .size(px(48.))
                                .rounded(px(10.)),
                        )
                    }),
            );
        if let Some(t) = self.elapsed {
            let secs = t.elapsed().as_secs();
            hero = hero.child(caption(format!(
                "Session   {:02}:{:02}",
                secs / 60,
                secs % 60
            )))
        }
        if let Some(policy) = self.session_policy {
            hero = hero.child(caption(policy.label()));
        }
        let panel = glass::plate(14.)
            .when(self.page == 0 && !compact, |d| d.max_w(px(560.)))
            .flex_1()
            .min_h_0()
            .flex()
            .flex_col()
            .when(self.page == 6, |d| {
                d.child(
                    div()
                        .flex()
                        .items_center()
                        .gap_2()
                        .px(px(22.))
                        .pt_3()
                        .pb_2()
                        .border_b_1()
                        .border_color(white(0.09))
                        .child(self.button("Engine", SettingsTab(true), self.engine_tab, cx))
                        .child(self.button("Launcher", SettingsTab(false), !self.engine_tab, cx)),
                )
            })
            .child(
                div()
                    .id((
                        "content",
                        self.page * 2 + usize::from(self.page == 6 && self.engine_tab),
                    ))
                    .flex_1()
                    .overflow_y_scroll()
                    .child(page),
            );
        let footer = div()
            .flex()
            .flex_none()
            .h(px(26.))
            .items_center()
            .gap_2()
            .child(
                div()
                    .size(px(6.))
                    .rounded_full()
                    .bg(rgb(if self.stop.is_some() {
                        0x85d1b7
                    } else {
                        0xe8b67a
                    })),
            )
            .child(
                div()
                    .flex_1()
                    .min_w_0()
                    .truncate()
                    .text_xs()
                    .text_color(white(0.73))
                    .child(self.message.clone()),
            )
            .child(div().text_xs().text_color(white(0.51)).child(if self.busy {
                "WORKING"
            } else {
                "LOCAL LIBRARY"
            }));
        div()
            .id("home")
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|s, e: &KeyDownEvent, _, cx| {
                if s.recovery.is_open() {
                    if e.keystroke.key == "escape" {
                        s.handle_recovery_event(recovery::RecoveryUiEvent::Close, cx);
                    }
                    return;
                }
                if s.delete_profile.is_some() {
                    if e.keystroke.key == "escape" {
                        s.action(CommandUi::DeleteProfileDecision(false), cx);
                        cx.notify();
                    }
                    return;
                }
                if s.legacy_warning {
                    if e.keystroke.key == "escape" {
                        s.action(CommandUi::LegacyDecision(false), cx);
                        cx.notify();
                    }
                    return;
                }
                if s.native_warning.is_some() || s.engine_warning.is_some() {
                    if e.keystroke.key == "escape" {
                        s.action(CommandUi::NativeDecision(false), cx);
                        cx.notify();
                    }
                    return;
                }
                if !matches!(s.page, 4 | 5) {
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
            .bg(rgb(0x101221))
            .text_color(white(1.))
            .font_family(horizon_theme::FONT)
            .child(self.scene.clone())
            .on_drop(
                cx.listener(|s, paths: &ExternalPaths, _, cx| {
                    if s.delete_profile.is_none() && !s.legacy_warning && s.native_warning.is_none() && s.engine_warning.is_none() { s.import(paths.paths().to_vec(), false, cx); }
                }),
            )
            .child(
                div()
                    .relative()
                    .size_full()
                    .flex()
                    .flex_col()
                    .child(self.titlebar(cx))
                    .child(
                        div()
                            .flex()
                            .flex_1()
                            .min_h_0()
                            .gap(px(14.))
                            .p(px(14.))
                            .child(rail)
                            .child(
                                div()
                                    .flex_1()
                                    .min_w_0()
                                    .flex()
                                    .flex_col()
                                    .gap(px(8.))
                                    .child(header)
                                    .when(self.import_state.is_visible(), |d| {
                                        let dismiss_entity = cx.entity().clone();
                                        let toggle_entity = cx.entity().clone();
                                        d.child(import_progress::render_import_progress(
                                            &self.import_state,
                                            move |_, cx| {
                                                let _ = dismiss_entity.update(cx, |s, cx| {
                                                    s.import_state = import_progress::ImportProgressSnapshot::default();
                                                    cx.notify();
                                                });
                                            },
                                            move |_, cx| {
                                                let _ = toggle_entity.update(cx, |s, cx| {
                                                    s.import_state.show_error_detail = !s.import_state.show_error_detail;
                                                    cx.notify();
                                                });
                                            },
                                        ))
                                    })
                                    .when(self.page == 0, |d| d.child(hero))
                                    .child(panel)
                                    .child(footer),
                            ),
                    ),
            )
            .when_some(self.delete_profile, |root, index| {
                root.child(div().absolute().inset_0().occlude().flex().items_center()
                    .justify_center().p_3().bg(gpui::black().opacity(0.75))
                    .child(div().flex().flex_col().gap_4().w_full().max_w(px(520.)).max_h(relative(0.95)).overflow_hidden().p_6()
                        .rounded(px(16.)).border_1().border_color(rgb(0x7c6140))
                        .bg(rgb(0x181a2a)).shadow_lg()
                        .child(div().text_xl().font_weight(FontWeight::SEMIBOLD)
                            .child(format!("Delete {}?", self.lib.profiles[index].title)))
                        .child(caption("This removes the Waygate profile from your library and archives its saves, mods, and settings. Shared assets and engines are not changed."))
                        .child(div().flex().justify_end().flex_wrap().gap_3()
                            .child(self.button("Cancel", DeleteProfileDecision(false), false, cx))
                            .child(self.button("Delete profile", DeleteProfileDecision(true), true, cx)))))
            })
            .when(self.legacy_warning, |root| {
                root.child(div().absolute().inset_0().occlude().flex().items_center()
                    .justify_center().p_3().bg(gpui::black().opacity(0.75))
                    .child(div().id("warning-dialog").flex().flex_col().gap_4().w_full().max_w(px(560.)).max_h(relative(0.95)).overflow_y_scroll().p_4()
                        .rounded(px(16.)).border_1().border_color(rgb(0x7c6140))
                        .bg(rgb(0x181a2a)).shadow_lg()
                        .child(div().text_xl().font_weight(FontWeight::SEMIBOLD).child("Back up before launching Legacy"))
                        .child(caption("Legacy uses this instance’s existing saves. The original engine may change them in ways ReCaver or your mods can’t read. Back up your saves before continuing."))
                        .child(caption("Enabled Kiwi mods may run native Android code. Launch only mods you trust. Desktop-only mods must be disabled for Legacy."))
                        .when(self.busy, |d| d.child(caption("Creating backup…")))
                        .when(!self.busy && !self.message.is_empty(), |d| d.child(caption(self.message.clone())))
                        .child(div().flex().justify_end().flex_wrap().gap_3()
                            .child(self.button("Cancel", CommandUi::LegacyDecision(false), false, cx))
                            .child(self.button("Back up saves", CommandUi::LegacyBackup, false, cx))
                            .child(self.button("Launch Legacy", CommandUi::LegacyDecision(true), true, cx)))))
            })
            .when_some(self.engine_warning.as_ref(), |root, warning| {
                root.child(div().absolute().inset_0().occlude().flex().items_center()
                    .justify_center().p_3().bg(gpui::black().opacity(0.75))
                    .child(div().id("warning-dialog").flex().flex_col().gap_4().w_full().max_w(px(560.)).max_h(relative(0.95)).overflow_y_scroll().p_4()
                        .rounded(px(16.)).border_1().border_color(rgb(0x7c6140))
                        .bg(rgb(0x181a2a)).shadow_lg()
                        .child(div().text_xl().font_weight(FontWeight::SEMIBOLD).child("Manual engine compatibility"))
                        .child(caption(recovery::readable_text(warning)))
                        .child(caption(if self.engine_trust_warning {
                            "Continue once, or remember only this exact executable and companion identity. Any byte change requires a new decision."
                        } else { "Continue for this launch only." }))
                        .child(div().flex().justify_end().flex_wrap().gap_3()
                            .child(self.button("Cancel", CommandUi::NativeDecision(false), false, cx))
                            .when(self.engine_trust_warning, |d| d.child(self.button("Trust exact copy", CommandUi::RememberEngine, false, cx)))
                            .child(self.button("Continue Anyway", CommandUi::NativeDecision(true), true, cx)))))
            })
            .when_some(self.native_warning.as_ref(), |root, warning| {
                root.child(self.native_warning_overlay(warning, cx))
            })
            .when_some(self.recovery.report.as_ref(), |root, report| {
                let entity = cx.entity().clone();
                root.child(recovery::render_recovery_overlay(
                    &self.recovery,
                    &self.report_for_display(report),
                    move |event, _, cx| {
                        let _ = entity.update(cx, |s, cx| s.handle_recovery_event(event, cx));
                    },
                ))
            })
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
                        title: Some(desktop::NAME.into()),
                        appears_transparent: true,
                        ..Default::default()
                    }),
                    window_decorations: Some(WindowDecorations::Client),
                    is_resizable: true,
                    is_minimizable: true,
                    app_id: Some(desktop::ID.into()),
                    icon: image::load_from_memory(desktop::ICON)
                        .ok()
                        .map(|img| Arc::new(img.into_rgba8())),
                    app_owns_titlebar_drag: true,
                    window_min_size: Some(size(px(760.), px(500.)).min(&bounds.size)),
                    ..Default::default()
                },
                move |window, cx| {
                    cx.new(move |cx| {
                        let scene = cx.new(|_| Dusk::new());
                        scene.update(cx, |d, _| {
                            d.set_motion(!lib.reduce_motion && window.is_window_active())
                        });
                        cx.observe_window_activation(window, |s: &mut Home, w, cx| {
                            s.scene.update(cx, |d, cx| {
                                d.set_motion(!s.lib.reduce_motion && w.is_window_active());
                                cx.notify();
                            });
                        })
                        .detach();
                        let (sender, events) = channel();
                        let mut home = Home {
                            detail: None,
                            query: String::new(),
                            focus: cx.focus_handle(),
                            scene,
                            frost_size: None,
                            launcher_icon: Arc::new(Image::from_bytes(
                                ImageFormat::Png,
                                desktop::ICON.to_vec(),
                            )),
                            swordigo_icon: Arc::new(Image::from_bytes(
                                ImageFormat::Png,
                                include_bytes!("../assets/swordigo-icon.png").to_vec(),
                            )),
                            page: 0,
                            engine_tab: true,
                            log: String::new(),
                            elapsed: None,
                            lib,
                            events,
                            sender,
                            stop: None,
                            native_warning: None,
                            engine_warning: None,
                            engine_trust_warning: false,
                            session_policy: None,
                            credential_status: None,
                            legacy_display_window: None,
                            delete_profile: None,
                            legacy_warning: false,
                            legacy_approved: false,
                            message: "Drop an APK, ZIP or trusted mod folder to import".into(),
                            busy: false,
                            checked: [false; 2],
                            play_after_check: false,
                            recovery: recovery::RecoveryUiState::default(),
                            import_state: import_progress::ImportProgressSnapshot::default(),
                            graphics_report: None,
                            verified_assets: None,
                            verified_engine: None,
                            engine_version: None,
                            engine_version_loading: None,
                            confirm_remove_stale: false,
                            health: health_panel::HealthMonitorState::default(),
                        };
                        home.start_health_monitor(cx);
                        home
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
