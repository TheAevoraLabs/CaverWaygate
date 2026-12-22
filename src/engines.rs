// SPDX-License-Identifier: GPL-3.0-only
use crate::library::{Library, Result, engine_command};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    fs::File,
    io::{Read, Seek, SeekFrom},
    path::{Path, PathBuf},
    process::Stdio,
    time::{Duration, Instant},
};

#[derive(Default, Serialize, Deserialize, Clone)]
#[serde(default)]
pub struct Engines {
    pub external: bool,
    pub managed: [PathBuf; 2],
    pub managed_identity: [Option<EngineIdentity>; 2],
    pub registered: Vec<Engine>,
}
#[derive(Serialize, Deserialize, Clone)]
pub struct Engine {
    pub path: PathBuf,
    pub light: bool,
    pub platform: String,
    pub sha256: String,
    pub preflight: bool,
    #[serde(default)]
    pub detection_warning: Option<String>,
    #[serde(default)]
    pub companion_sha256: Option<String>,
}

#[derive(Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct EngineIdentity {
    executable: String,
    companion: Option<String>,
}

fn hash(path: &Path) -> Result<String> {
    let mut file = File::open(path)?;
    if !file.metadata()?.is_file() { return Err("Engine input is not a regular file".into()); }
    let mut hash = Sha256::new();
    std::io::copy(&mut file, &mut hash)?;
    Ok(format!("{:x}", hash.finalize()))
}

pub(crate) fn verify_executable_format(path: &Path) -> Result<()> {
    let mut file = File::open(path)?;
    let mut magic = [0u8; 20];
    file.read_exact(&mut magic)?;
    if cfg!(windows) {
        if &magic[..2] != b"MZ" { return Err("Expected a Windows executable".into()); }
        file.seek(SeekFrom::Start(0x3c))?;
        let mut offset = [0u8; 4];
        file.read_exact(&mut offset)?;
        file.seek(SeekFrom::Start(u32::from_le_bytes(offset).into()))?;
        let mut coff = [0u8; 24];
        file.read_exact(&mut coff)?;
        let machine = u16::from_le_bytes([coff[4],coff[5]]);
        let flags = u16::from_le_bytes([coff[22],coff[23]]);
        if &coff[..4] != b"PE\0\0" || flags & 0x2002 != 0x0002
            || (cfg!(target_arch="x86_64") && machine != 0x8664)
            || (cfg!(target_arch="aarch64") && machine != 0xaa64)
        { return Err("Incompatible Windows engine architecture or executable type".into()); }
    } else {
        // An explicitly trusted executable script is a supported Linux wrapper.
        if &magic[..2] == b"#!" { return Ok(()); }
        if &magic[..4] != b"\x7fELF" || magic[4] != 2 || magic[5] != 1 {
            return Err("Expected a compatible 64-bit Linux engine".into());
        }
        let machine = u16::from_le_bytes([magic[18], magic[19]]);
        let kind = u16::from_le_bytes([magic[16], magic[17]]);
        if !matches!(kind,2|3)
            || (cfg!(target_arch="x86_64") && machine != 62)
            || (cfg!(target_arch="aarch64") && machine != 183)
        { return Err("Incompatible Linux engine architecture or executable type".into()); }
    }
    Ok(())
}

fn engine_identity(path: &Path, require_companion: bool) -> Result<EngineIdentity> {
    verify_executable_format(path)?;
    let companion = if cfg!(windows) {
        let dll = path.with_file_name("SDL3.dll");
        if !require_companion && !dll.exists() { None } else {
            Some(hash(&dll).map_err(|e| format!("Engine companion SDL3.dll is unreadable: {e}"))?)
        }
    } else { None };
    Ok(EngineIdentity { executable: hash(path)?, companion })
}
pub(crate) fn identity(path: &Path) -> Result<EngineIdentity> {
    engine_identity(path, true)
}
pub fn probe(path: &Path) -> Result<(bool, bool)> {
    capabilities(path).map(|(light, preflight, _, _)| (light, preflight))
}
pub fn version(path: &Path) -> Option<String> {
    capabilities(path).ok()?.3
}
pub(crate) fn capabilities(path: &Path) -> Result<(bool, bool, bool, Option<String>)> {
    let mut child = engine_command(path)
        .arg("--capabilities-json")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()?;
    let mut output = child.stdout.take().unwrap();
    let mut bytes = Vec::new();
    let until = Instant::now() + Duration::from_secs(10);
    loop {
        let exited = child.try_wait()?;
        if let Err(e) = crate::session_pipe::drain(&mut output, |chunk| {
            if bytes.len() <= 65536 {
                bytes.extend_from_slice(chunk);
            }
        }) {
            let _ = child.kill();
            let _ = child.wait();
            return Err(e.into());
        }
        if bytes.len() > 65536 {
            let _ = child.kill();
            let _ = child.wait();
            return Err("Oversized engine capabilities".into());
        }
        if let Some(code) = exited {
            if !code.success() {
                return Err(format!("Engine capability probe exited with {code}. Check its runtime dependencies and try running --capabilities-json directly.").into());
            }
            break;
        }
        if Instant::now() > until {
            let _ = child.kill();
            let _ = child.wait();
            return Err("Engine capability check timed out".into());
        }
        std::thread::sleep(Duration::from_millis(20));
    }
    // Accept a single capabilities record among ordinary informational lines.
    // Never invent protocol fields or silently choose between conflicting records.
    let bytes = bytes.strip_prefix(&[0xef, 0xbb, 0xbf]).unwrap_or(&bytes);
    let info = if let Ok(value) = serde_json::from_slice::<serde_json::Value>(bytes) {
        value
    } else {
        let mut records = bytes.split(|b| *b == b'\n')
            .filter_map(|line| serde_json::from_slice::<serde_json::Value>(line).ok())
            .filter(|value| value.get("rcsp").is_some());
        let info = records.next().ok_or("No RCSP capabilities record returned by engine")?;
        if records.next().is_some() { return Err("Multiple engine capabilities records".into()); }
        info
    };
    if bytes.len() > 65536 || info["rcsp"] != 1 || info["explicitMods"] != true {
        return Err("Engine lacks RCSP/1 explicit mods".into());
    }
    let light = match info["variant"].as_str() {
        Some("light") => true,
        Some("nightly") => false,
        _ => return Err("Unsupported ReCaver edition".into()),
    };
    Ok((
        light,
        info["nativeModPreflight"] == true,
        info["startupV1"] == true,
        info["build"].as_str().map(str::to_owned),
    ))
}
impl Library {
    pub fn engine(&self, light: bool) -> &Path {
        let i = light as usize;
        let managed = &self.runtimes.managed[i];
        if !self.runtimes.external && !managed.as_os_str().is_empty() {
            managed
        } else {
            &self.engines[i]
        }
    }
    fn expected_engine_identity(&self, light: bool) -> Option<EngineIdentity> {
        let selected = self.engine(light);
        let slot = light as usize;
        if !self.runtimes.external && !self.runtimes.managed[slot].as_os_str().is_empty() {
            return self.runtimes.managed_identity[slot].clone();
        }
        self.runtimes.registered.iter().find(|e| {
            e.path == selected && e.light == light && e.platform == env!("WAYGATE_TARGET")
        }).map(|e| EngineIdentity {
            executable: e.sha256.clone(),
            companion: e.companion_sha256.clone(),
        })
    }

    pub(crate) fn expected_engine_hash(&self, light: bool) -> Option<String> {
        self.expected_engine_identity(light).map(|i| i.executable)
    }

    fn selected_engine_is_managed(&self, light: bool) -> bool {
        !self.runtimes.external && !self.runtimes.managed[light as usize].as_os_str().is_empty()
    }

    /// Capture exact bytes before asking for consent; consent is only for that snapshot.
    pub(crate) fn launch_engine_identity(&self, light: bool) -> Result<(EngineIdentity, Option<String>)> {
        if !self.registration_current()? {
            return Err("Library changed in another session. Refresh Waygate before verifying.".into());
        }
        let managed = self.selected_engine_is_managed(light);
        let found = engine_identity(self.engine(light), managed)?;
        let expected = self.expected_engine_identity(light);
        let warning = match expected {
            Some(expected) if expected == found => None,
            _ if managed => Some("This managed engine does not match its recorded installation identity. Repair is recommended; continuing runs the current copy for this session without approving it as a catalog download.".into()),
            Some(_) => Some("The manually selected engine executable or companion has changed since registration. Run this copy only if you trust it.".into()),
            None => Some("The manually selected engine has no recorded identity. Run this copy only if you trust it.".into()),
        };
        Ok((found, warning))
    }

    pub(crate) fn recheck_launch_identity(&self, light: bool, accepted: &EngineIdentity) -> Result<()> {
        if engine_identity(self.engine(light), self.selected_engine_is_managed(light))? != *accepted
            || !self.registration_current()? {
            return Err("Engine or registration changed during approval. Refresh and try again.".into());
        }
        Ok(())
    }

    pub(crate) fn launch_engine_capabilities(&self, light: bool, accepted: &EngineIdentity) -> Result<(bool, bool, bool, Option<String>)> {
        let selected = self.engine(light);
        let managed = self.selected_engine_is_managed(light);
        if engine_identity(selected, managed)? != *accepted || !self.registration_current()? {
            return Err("Engine or registration changed during approval. Refresh and try again.".into());
        }
        let info = capabilities(selected)?;
        if info.0 != light { return Err("Detected edition differs from selected engine slot".into()); }
        if engine_identity(selected, managed)? != *accepted || !self.registration_current()? {
            return Err("Engine or registration changed during verification. Refresh and try again.".into());
        }
        Ok(info)
    }

    pub(crate) fn verified_engine_capabilities(
        &self, light: bool,
    ) -> Result<(bool, bool, bool, Option<String>)> {
        let (found, warning) = self.launch_engine_identity(light)?;
        if let Some(warning) = warning { return Err(warning.into()); }
        self.launch_engine_capabilities(light, &found)
    }

    pub(crate) fn inspect_selected_engine(&self, light: bool) -> Result<(bool, bool, bool, Option<String>, Option<String>)> {
        let (found, warning) = self.launch_engine_identity(light)?;
        // User explicitly requested a diagnostic probe. Do not require an old
        // checksum to match, and do not change registered identity.
        let (edition, preflight, structured, version) = self.launch_engine_capabilities(light, &found)?;
        Ok((edition, preflight, structured, version, warning))
    }

    fn bind_external(&mut self, light: bool, path: PathBuf) {
        self.engines[light as usize] = path;
        self.runtimes.external = true;
        self.profiles[self.selected].choose_engine(if light {
            crate::library::EngineProfile::Light
        } else {
            crate::library::EngineProfile::Nightly
        });
    }

    pub(crate) fn select_registered_engine(&mut self, index: usize) -> Result<()> {
        let e = self.runtimes.registered.get(index).ok_or("Engine is no longer registered")?.clone();
        let mut next = self.clone();
        next.bind_external(e.light, e.path);
        next.save()?;
        *self = next;
        Ok(())
    }

    pub fn register(&mut self, path: &Path) -> Result<()> {
        let path = path.canonicalize()?;
        let expected = engine_identity(&path, false)?;
        let (light, preflight, detection_warning) = match probe(&path) {
            Ok((light, preflight)) => (light, preflight, None),
            Err(e) => {
                let stem = path.file_stem().and_then(|s| s.to_str()).unwrap_or("").to_ascii_lowercase();
                let light = if stem.contains("light") { true }
                    else if stem.contains("nightly") { false }
                    else { self.profile().light };
                (light, false, Some(e.to_string()))
            }
        };
        if engine_identity(&path, false)? != expected { return Err("Engine changed during registration".into()); }
        let engine = Engine {
            path: path.clone(),
            light,
            platform: env!("WAYGATE_TARGET").into(),
            sha256: expected.executable,
            preflight,
            detection_warning,
            companion_sha256: expected.companion,
        };
        let mut next = self.clone();
        next.runtimes.registered.retain(|e| e.path != path);
        next.runtimes.registered.push(engine);
        next.bind_external(light, path);
        next.save()?;
        *self = next;
        Ok(())
    }
}
