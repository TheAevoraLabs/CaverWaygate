// SPDX-License-Identifier: GPL-3.0-only
use crate::library::{Library, Result, engine_command};
use crate::engine_trust::{self, Capabilities, Official};
use std::collections::BTreeMap;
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

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct EngineIdentity {
    pub(crate) executable: String,
    companion: Option<String>,
    #[serde(default)]
    pub(crate) companions: BTreeMap<String,String>,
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
    let path=path.canonicalize()?;
    let mut companions=BTreeMap::new();
    // Sibling loadable libraries belong to the exact local identity, not just
    // a filename. Extra libraries beside a signed engine invalidate official trust.
    for entry in std::fs::read_dir(path.parent().ok_or("Engine has no parent")?)? {
        let entry=entry?;
        let name=entry.file_name();
        let Some(name)=name.to_str() else { continue; };
        let normalized=if cfg!(windows) {name.to_ascii_lowercase()} else {name.to_owned()};
        let library=if cfg!(windows) {normalized.ends_with(".dll")}
                    else {normalized.ends_with(".so") || normalized.contains(".so.")};
        if library {
            if companions.insert(normalized,hash(&entry.path())?).is_some() {
                return Err("Duplicate engine companion identity".into());
            }
        }
    }
    let companion=companions.get("sdl3.dll").cloned();
    if cfg!(windows) && require_companion && companion.is_none() {
        return Err("Missing SDL3.dll companion".into());
    }
    Ok(EngineIdentity { executable: hash(&path)?, companion, companions })
}
pub(crate) fn identity(path: &Path) -> Result<EngineIdentity> {
    engine_identity(path, true)
}
#[derive(Debug)]
pub(crate) struct Detected {
    pub light: bool,
    pub capabilities: Capabilities,
    pub description: Option<String>,
    pub build: Option<u64>,
    pub release_build: Option<u64>,
}
impl Detected {
    fn result(self)->(bool,bool,bool,Option<String>){
        (self.light,self.capabilities.native_mod_preflight,self.capabilities.startup_v1,self.description)
    }
}
// Only called after signed package/identity validation or explicit manual consent.
pub(crate) fn capabilities(path: &Path) -> Result<Detected> {
    let path=path.canonicalize()?;
    let mut child = engine_command(&path)
        .current_dir(path.parent().ok_or("Engine has no parent")?)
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
    if info["platform"].as_str().is_some_and(|v|v!=std::env::consts::OS)
        || info["architecture"].as_str().is_some_and(|v|v!=std::env::consts::ARCH) {
        return Err("Engine capability platform/architecture mismatch".into());
    }
    let description=info["build"].as_str().map(str::to_owned);
    let from_description=description.as_deref().and_then(engine_trust::build_number);
    let numeric=info["absoluteBuild"].as_u64();
    if numeric.is_some() && from_description.is_some() && numeric!=from_description {
        return Err("Engine reported conflicting absolute build IDs".into());
    }
    let release_build=description.as_deref().and_then(engine_trust::release_build);
    Ok(Detected {light, capabilities:serde_json::from_value(info.clone())?,
        description,build:numeric.or(from_description),release_build})
}
pub(crate) fn verify_detected(info: &Detected, official: &Official)->Result<()> {
    if info.light!=official.light || info.build.is_none_or(|n|n<engine_trust::MIN_OFFICIAL_BUILD) ||
        official.build.is_some_and(|n|info.build!=Some(n)) ||
        info.release_build!=Some(official.release_build) ||
        official.capabilities.as_ref().is_some_and(|caps|caps!=&info.capabilities) ||
        official.description.as_ref().is_some_and(|desc|Some(desc)!=info.description.as_ref()) {
        return Err("Engine probe contradicts authenticated identity or capability metadata".into());
    }
    Ok(())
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
            companions: BTreeMap::new(),
        })
    }

    pub(crate) fn expected_engine_hash(&self, light: bool) -> Option<String> {
        self.expected_engine_identity(light).map(|i| i.executable)
    }

    /// Capture exact bytes before asking for consent; consent is only for that snapshot.
    pub(crate) fn launch_engine_identity(&self, light: bool) -> Result<(EngineIdentity, Option<String>)> {
        if !self.registration_current()? {
            return Err("Library changed in another session. Refresh Waygate before verifying.".into());
        }
        let selected=self.engine(light);
        let found = engine_identity(selected, false)?;
        let proof=engine_trust::official(selected,&found);
        let warning=match proof {
            Ok(Some(official)) if official.light==light => None,
            proof => {
                let reason=match proof {
                    Ok(Some(_))=>"Signed engine edition differs from selected slot".to_owned(),
                    Ok(None)=>"No authenticated Aevora engine identity was found".to_owned(),
                    Err(e)=>format!("Official engine authenticity could not be verified: {e}"),
                };
                if engine_trust::manually_approved(&self.root,selected,light,&found).unwrap_or(false) {
                    None
                } else {
                    let changed=self.expected_engine_identity(light).is_some_and(|old|
                        old.executable!=found.executable || old.companion!=found.companion);
                    let previous=if changed {"Previously registered files changed. "} else {""};
                    Some(format!("{previous}{reason}. SHA-256 {}…; {} companion(s). This is a manual trust decision, not official verification. Continue only if you trust the exact current files.",
                        &found.executable[..12],found.companions.len()))
                }
            }
        };
        Ok((found, warning))
    }

    pub(crate) fn selected_engine_trust_label(&self,light:bool)->Result<&'static str>{
        let path=self.engine(light);
        let id=engine_identity(path,false)?;
        if engine_trust::official(path,&id).ok().flatten().is_some_and(|m|m.light==light) {
            Ok("Official Aevora signature")
        }else if engine_trust::manually_approved(&self.root,path,light,&id)? {
            Ok("Manually trusted exact copy")
        }else {Ok("Unverified manual engine")}
    }

    pub(crate) fn remember_selected_engine(&self, light:bool, accepted:&EngineIdentity)->Result<()> {
        self.recheck_launch_identity(light,accepted)?;
        engine_trust::remember_manual(&self.root,self.engine(light),light,accepted)
    }

    pub(crate) fn recheck_launch_identity(&self, light: bool, accepted: &EngineIdentity) -> Result<()> {
        if engine_identity(self.engine(light), false)? != *accepted
            || !self.registration_current()? {
            return Err("Engine or registration changed during approval. Refresh and try again.".into());
        }
        Ok(())
    }

    pub(crate) fn launch_engine_capabilities(&self, light: bool, accepted: &EngineIdentity, allow_manual: bool) -> Result<(bool, bool, bool, Option<String>)> {
        let selected = self.engine(light);
        self.recheck_launch_identity(light,accepted)?;
        let official=engine_trust::official(selected,accepted).ok().flatten().filter(|m|m.light==light);
        if official.is_none() && !allow_manual &&
            !engine_trust::manually_approved(&self.root,selected,light,accepted).unwrap_or(false) {
            return Err("Engine trust changed before capability verification; explicit manual approval required".into());
        }
        let info=capabilities(selected)?;
        if info.light!=light {return Err("Detected edition differs from selected engine slot".into());}
        if let Some(proof)=official {verify_detected(&info,&proof)?;}
        self.recheck_launch_identity(light,accepted)?;
        Ok(info.result())
    }

    pub(crate) fn verified_engine_capabilities(
        &self, light: bool,
    ) -> Result<(bool, bool, bool, Option<String>)> {
        let (found, warning) = self.launch_engine_identity(light)?;
        if let Some(warning) = warning { return Err(warning.into()); }
        self.launch_engine_capabilities(light, &found, false)
    }

    pub(crate) fn inspect_selected_engine(&self, light: bool) -> Result<(bool, bool, bool, Option<String>, Option<String>)> {
        let (found, warning) = self.launch_engine_identity(light)?;
        if let Some(warning)=warning {return Err(format!("{warning} Use Play to approve this exact copy before probing.").into());}
        let (edition, preflight, structured, version) = self.launch_engine_capabilities(light, &found, false)?;
        Ok((edition, preflight, structured, version, None))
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
        // Registration itself is read-only: a drop/import must not run unknown code.
        let (light, preflight, detection_warning) = match engine_trust::official(&path,&expected) {
            Ok(Some(official)) => (official.light,official.capabilities.as_ref().is_some_and(|c|c.native_mod_preflight),None),
            proof => {
                let stem=path.file_stem().and_then(|s|s.to_str()).unwrap_or("").to_ascii_lowercase();
                let light=if stem.contains("light"){true}else if stem.contains("nightly"){false}else{self.profile().light};
                let warning=match proof {Err(e)=>e.to_string(),_=>"Manual engine: capability detection deferred until explicit trust".into()};
                (light,false,Some(warning))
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
