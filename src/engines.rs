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

fn verify_executable_format(path: &Path) -> Result<()> {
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

pub(crate) fn identity(path: &Path) -> Result<EngineIdentity> {
    verify_executable_format(path)?;
    let companion = if cfg!(windows) {
        Some(hash(&path.with_file_name("SDL3.dll"))
            .map_err(|e| format!("Required engine companion SDL3.dll is missing or unreadable: {e}"))?)
    } else { None };
    Ok(EngineIdentity { executable: hash(path)?, companion })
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
                return Err("Engine capability check failed".into());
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
    let info: serde_json::Value = serde_json::from_slice(&bytes)?;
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

    pub(crate) fn verified_engine_capabilities(
        &self, light: bool,
    ) -> Result<(bool, bool, bool, Option<String>)> {
        if !self.registration_current()? {
            return Err("Library changed in another session. Refresh Waygate before verifying.".into());
        }
        let selected = self.engine(light);
        if !selected.is_file() { return Err("Selected engine is missing. Locate or repair it.".into()); }
        let expected = self.expected_engine_identity(light).ok_or(
            "Engine has no verified identity. Explicitly re-register or repair it before it can run.")?;
        if identity(selected)? != expected {
            return Err("Engine executable or companion changed. Verify and explicitly re-register or repair it.".into());
        }
        let info = capabilities(selected)?;
        if info.0 != light { return Err("Wrong engine edition for this profile".into()); }
        if identity(selected)? != expected || !self.registration_current()? {
            return Err("Engine or registration changed during verification. Refresh and try again.".into());
        }
        Ok(info)
    }

    pub fn register(&mut self, path: &Path) -> Result<()> {
        let path = path.canonicalize()?;
        let expected = identity(&path)?;
        let (light, preflight) = probe(&path)?;
        if identity(&path)? != expected { return Err("Engine changed during registration".into()); }
        let engine = Engine {
            path: path.clone(),
            light,
            platform: env!("WAYGATE_TARGET").into(),
            sha256: expected.executable,
            preflight,
            companion_sha256: expected.companion,
        };
        let mut next = self.clone();
        next.runtimes.registered.retain(|e| e.path != path);
        next.runtimes.registered.push(engine);
        next.engines[light as usize] = path;
        next.runtimes.external = true;
        next.profiles[next.selected].light = light;
        next.save()?;
        *self = next;
        Ok(())
    }
}
