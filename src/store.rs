// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only
use crate::library::{Library, Result};
use base64::{Engine, engine::general_purpose::STANDARD};
use ring::signature::{RSA_PKCS1_2048_8192_SHA256, UnparsedPublicKey};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    fs,
    path::{Path, PathBuf},
    time::Duration,
};

const ROOT: &str = "https://theaevoralabs.github.io/ReCaver-SDK/mods/";
const KIWI: &str = "https://raw.githubusercontent.com/lw-kizii/_/main/launcher-data/store.json";
const LIMIT: u64 = 64 * 1024 * 1024;

#[derive(Clone, Default, Deserialize, Serialize)]
#[serde(default)]
pub struct Listing {
    pub id: String,
    pub name: String,
    pub author: String,
    pub description: String,
    #[serde(rename = "longDescription", alias = "long_description")]
    pub long: String,
    pub version: String,
    pub icon: String,
    #[serde(rename = "downloadUrl", alias = "url", alias = "download")]
    url: String,
    sha256: String,
    bytes: u64,
    #[serde(skip)]
    pub official: bool,
    #[serde(skip)]
    pub downloads: Option<u64>,
    #[serde(skip)]
    pub art: Option<PathBuf>,
}
impl Listing {
    pub fn source(&self) -> &'static str {
        if self.official {
            "Aevora · Signed"
        } else {
            "Kiwi · Unsigned"
        }
    }
    fn verify(&self, data: &[u8]) -> Result<()> {
        if self.official
            && (data.len() as u64 != self.bytes
                || format!("{:x}", Sha256::digest(data)) != self.sha256)
        {
            return Err("Aevora package verification failed".into());
        }
        Ok(())
    }
}
use ureq::unversioned::{
    resolver::{DefaultResolver, ResolvedSocketAddrs, Resolver},
    transport::{DefaultConnector, NextTimeout},
};
// ureq stops at the first connect timeout. Rotate the system resolver's answers
// on retry, keeping the original hostname for HTTPS and certificate validation.
#[derive(Debug)]
struct RetryResolver(usize);
impl Resolver for RetryResolver {
    fn resolve(
        &self,
        uri: &ureq::http::Uri,
        config: &ureq::config::Config,
        timeout: NextTimeout,
    ) -> std::result::Result<ResolvedSocketAddrs, ureq::Error> {
        let result = DefaultResolver::default().resolve(uri, config, timeout)?;
        let mut list: Vec<_> = result.iter().copied().collect();
        list.sort();
        let offset = self.0 % list.len();
        list.rotate_left(offset);
        let mut out = self.empty();
        for a in list {
            out.push(a)
        }
        Ok(out)
    }
}
fn get(url: &str, limit: u64, signed: bool) -> Result<Vec<u8>> {
    if !url.starts_with("https://") {
        return Err("HTTPS required".into());
    }
    let config = ureq::Agent::config_builder()
        .https_only(true)
        .timeout_connect(Some(Duration::from_secs(4)))
        .max_redirects(if signed { 0 } else { 5 })
        .timeout_global(Some(Duration::from_secs(if limit > 4_194_304 {
            120
        } else {
            14
        })))
        .build();
    let mut attempt = 0;
    let mut response = loop {
        let agent = ureq::Agent::with_parts(
            config.clone(),
            DefaultConnector::default(),
            RetryResolver(attempt),
        );
        match agent.get(url).call() {
            Err(ureq::Error::Timeout(_) | ureq::Error::Io(_)) if attempt < 3 && limit > 4194304 => {
                attempt += 1
            }
            result => break result?,
        }
    };
    if response.status() != 200 {
        return Err(format!("HTTP {}", response.status()).into());
    }
    let data = response
        .body_mut()
        .with_config()
        .limit(limit + 1)
        .read_to_vec()?;
    if data.len() as u64 > limit {
        return Err("Download exceeds size limit".into());
    }
    Ok(data)
}
fn parse(data: &[u8], official: bool) -> Result<Vec<Listing>> {
    let mut entries: Vec<Listing> = if official {
        let parts: Vec<_> = data.split(|b| *b == b'\n').collect();
        if parts.len() != 3 || !parts[2].is_empty() {
            return Err("Invalid signed catalog envelope".into());
        }
        let payload = STANDARD.decode(parts[0])?;
        let signature = STANDARD.decode(parts[1])?;
        UnparsedPublicKey::new(
            &RSA_PKCS1_2048_8192_SHA256,
            include_bytes!("../assets/store.der"),
        )
        .verify(&payload, &signature)
        .map_err(|_| "Aevora signature verification failed")?;
        let mut json: serde_json::Value = serde_json::from_slice(&payload)?;
        if json["schema"] != "aevora-mods/1" {
            return Err("Unsupported Aevora schema".into());
        }
        serde_json::from_value(json["mods"].take())?
    } else {
        serde_json::from_slice(data)?
    };
    for e in &mut entries {
        if official {
            if !(1..=LIMIT).contains(&e.bytes)
                || e.sha256.len() != 64
                || !e
                    .sha256
                    .bytes()
                    .all(|b| b.is_ascii_digit() || matches!(b, b'a'..=b'f'))
                || e.version.is_empty()
            {
                return Err("Invalid Aevora package metadata".into());
            }
            e.url = format!("{ROOT}{}.zip", e.sha256);
        }
        e.official = official;
        if e.name.is_empty() {
            e.name = e.id.clone()
        }
    }
    entries.retain(|e| !e.id.is_empty() && e.url.starts_with("https://"));
    Ok(entries)
}
fn thumbnail(data: &[u8]) -> Result<image::DynamicImage> {
    let mut reader = image::ImageReader::new(std::io::Cursor::new(data)).with_guessed_format()?;
    let mut limits = image::Limits::default();
    limits.max_image_width = Some(4096);
    limits.max_image_height = Some(4096);
    reader.limits(limits);
    Ok(reader.decode()?.thumbnail(160, 160))
}
fn artwork(dir: &Path, url: &str) -> Result<PathBuf> {
    let path = dir.join(format!("{:x}.png", Sha256::digest(url.as_bytes())));
    if !path.is_file() {
        thumbnail(&get(url, 4 * 1024 * 1024, false)?)?.save(&path)?;
    }
    Ok(path)
}
fn feed(dir: &Path, official: bool) -> Result<(Vec<Listing>, bool)> {
    let (url, name) = if official {
        (format!("{ROOT}catalog"), "aevora")
    } else {
        (KIWI.to_string(), "kiwi")
    };
    let cache = dir.join(name);
    let (mut entries, cached) = match get(&url, 262144, official) {
        Ok(bytes) => {
            let entries = parse(&bytes, official)?;
            fs::write(&cache, bytes)?;
            (entries, false)
        }
        Err(error) => {
            if !cache.exists() {
                return Err(error);
            }
            (parse(&fs::read(cache)?, official)?, true)
        }
    };
    if !official {
        if let Some(releases) = get(
            "https://api.github.com/repos/lw-kizii/_/releases",
            4194304,
            false,
        )
        .ok()
        .and_then(|bytes| serde_json::from_slice::<Vec<serde_json::Value>>(&bytes).ok())
        {
            for asset in releases
                .iter()
                .filter_map(|r| r["assets"].as_array())
                .flatten()
            {
                for e in &mut entries {
                    if asset["name"].as_str() == e.url.rsplit('/').next() {
                        e.downloads = asset["download_count"].as_u64();
                    }
                }
            }
        }
    }
    for e in &mut entries {
        if !e.icon.is_empty() {
            e.art = artwork(dir, &e.icon).ok()
        }
    }
    Ok((entries, cached))
}
impl Library {
    pub fn refresh(&mut self) -> Result<()> {
        let dir = self.root.join("catalog");
        fs::create_dir_all(&dir)?;
        self.catalog.clear();
        let mut notes = vec![];
        std::thread::scope(|scope| {
            let handles = [true, false].map(|official| {
                let dir = &dir;
                scope.spawn(move || feed(dir, official).map_err(|e| e.to_string()))
            });
            for (name, handle) in ["Aevora", "Kiwi"].into_iter().zip(handles) {
                match handle.join().expect("feed worker") {
                    Ok((items, cached)) => {
                        notes.push(format!(
                            "{name} {}{}",
                            items.len(),
                            if cached { " (cached)" } else { "" }
                        ));
                        self.catalog.extend(items)
                    }
                    Err(e) => notes.push(format!("{name}: {e}")),
                }
            }
        });
        self.feed_status = notes.join("   ·   ");
        Ok(())
    }
    pub fn install(&mut self, index: usize) -> Result<()> {
        let item = self.catalog.get(index).ok_or("Catalog changed")?.clone();
        let bytes = get(
            &item.url,
            if item.official {
                item.bytes
            } else {
                512 * 1024 * 1024
            },
            item.official,
        )?;
        item.verify(&bytes)?;
        let dir = self
            .root
            .join(format!("download-{}", crate::library::stamp()));
        fs::create_dir(&dir)?;
        let zip = dir.join("package.zip");
        fs::write(&zip, bytes)?;
        let result = self.import_package(&zip, Some(&item));
        let _ = fs::remove_dir_all(dir);
        result
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn unsigned_cannot_claim_official() -> Result<()> {
        let list = parse(
            br#"[{"id":"test","download":"https://example.org","official":true}]"#,
            false,
        )?;
        assert!(!list[0].official);
        let package = Listing {
            official: true,
            bytes: 3,
            sha256: format!("{:x}", Sha256::digest(b"abc")),
            ..Default::default()
        };
        package.verify(b"abc")?;
        assert!(package.verify(b"abd").is_err());
        assert!(package.verify(b"ab").is_err());
        assert!(parse(b"e30=\nYWJj\n", true).is_err());
        Ok(())
    }
    #[test]
    fn store_thumbnails_retain_supported_formats() -> Result<()> {
        use image::ImageFormat::{Gif, Jpeg, Png, WebP};
        let original = image::DynamicImage::new_rgb8(240, 120);
        for format in [Png, Jpeg, WebP, Gif] {
            let mut bytes = std::io::Cursor::new(Vec::new());
            original.write_to(&mut bytes, format)?;
            let art = thumbnail(bytes.get_ref())?;
            assert_eq!((art.width(), art.height()), (160, 80), "{format:?}");
        }
        Ok(())
    }
    #[test]
    #[ignore = "uses the live ReLaunch catalogs"]
    fn live_catalogs() -> Result<()> {
        let root = std::env::temp_dir().join(format!("waygate-store-{}", crate::library::stamp()));
        let mut lib = Library {
            root: root.clone(),
            profiles: vec![Default::default()],
            ..Default::default()
        };
        lib.refresh()?;
        println!("{}", lib.feed_status);
        for id in ["org.aevora.multiplayer", "net.kiwi.cli"] {
            let i = lib
                .catalog
                .iter()
                .position(|m| m.id == id)
                .ok_or("missing listing")?;
            lib.install(i)?;
            println!("{} {:?}", lib.profile().title, lib.profile().blocked);
            assert_eq!(
                lib.profile().blocked.is_some(),
                id == "org.aevora.multiplayer"
            );
        }
        let mut envelope = fs::read(root.join("catalog/aevora"))?;
        envelope[4] ^= 1;
        assert!(parse(&envelope, true).is_err());
        fs::remove_dir_all(root)?;
        Ok(())
    }
}
