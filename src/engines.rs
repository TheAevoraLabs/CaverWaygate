// SPDX-License-Identifier: GPL-3.0-only
use crate::library::{Library, Result, engine_command};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    fs::File,
    io::Read,
    path::{Path, PathBuf},
    process::Stdio,
    time::{Duration, Instant},
};

#[derive(Default, Serialize, Deserialize, Clone)]
#[serde(default)]
pub struct Engines {
    pub external: bool,
    pub managed: [PathBuf; 2],
    pub registered: Vec<Engine>,
}
#[derive(Serialize, Deserialize, Clone)]
pub struct Engine {
    pub path: PathBuf,
    pub light: bool,
    pub platform: String,
    pub sha256: String,
    pub preflight: bool,
}
pub fn probe(path: &Path) -> Result<(bool, bool)> {
    let mut child = engine_command(path)
        .arg("--capabilities-json")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()?;
    let mut output = child.stdout.take().unwrap();
    let (tx, rx) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        let mut bytes = Vec::new();
        let _ = tx.send(
            output
                .by_ref()
                .take(65537)
                .read_to_end(&mut bytes)
                .map(|_| bytes),
        );
    });
    let until = Instant::now() + Duration::from_secs(10);
    loop {
        if let Some(code) = child.try_wait()? {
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
    let bytes = rx.recv_timeout(Duration::from_secs(1))??;
    let info: serde_json::Value = serde_json::from_slice(&bytes)?;
    if bytes.len() > 65536 || info["rcsp"] != 1 || info["explicitMods"] != true {
        return Err("Engine lacks RCSP/1 explicit mods".into());
    }
    let light = match info["variant"].as_str() {
        Some("light") => true,
        Some("nightly") => false,
        _ => return Err("Unsupported ReCaver edition".into()),
    };
    Ok((light, info["nativeModPreflight"] == true))
}
impl Library {
    pub fn engine(&self, light: bool) -> &Path {
        let i = light as usize;
        let managed = &self.runtimes.managed[i];
        if !self.runtimes.external && managed.is_file() {
            managed
        } else {
            &self.engines[i]
        }
    }
    pub fn register(&mut self, path: &Path) -> Result<()> {
        let path = path.canonicalize()?;
        let (light, preflight) = probe(&path)?;
        let mut hash = Sha256::new();
        std::io::copy(&mut File::open(&path)?, &mut hash)?;
        let engine = Engine {
            path: path.clone(),
            light,
            platform: env!("WAYGATE_TARGET").into(),
            sha256: format!("{:x}", hash.finalize()),
            preflight,
        };
        self.runtimes.registered.retain(|e| e.path != path);
        self.runtimes.registered.push(engine);
        self.engines[light as usize] = path;
        self.runtimes.external = true;
        self.profiles[self.selected].light = light;
        self.save()
    }
}
