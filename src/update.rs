// SPDX-License-Identifier: GPL-3.0-only
use crate::library::{Library, Result, stamp};
#[cfg(test)]
use base64::{Engine, engine::general_purpose::STANDARD};
use crate::engine_trust;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    env,
    fs::{self, File},
    io::{self, Read, Write},
    path::{Path, PathBuf},
    time::{Duration, SystemTime, UNIX_EPOCH},
};

const PAGES: &str = "https://theaevoralabs.github.io/ReCaver-SDK/update/desktop";
const RELEASES: &str = "https://github.com/TheAevoraLabs/ReCaver-SDK/releases/download";
#[derive(Serialize, Deserialize, Debug, Clone, PartialEq, Eq)]
#[serde(deny_unknown_fields)]
struct Catalog {
    schema: String,
    product: String,
    channel: String,
    platform: String,
    edition: String,
    sequence: u64,
    expires: u64,
    artifact: u64,
    build: u64,
    version: String,
    size: u64,
    sha256: String,
    withdrawn: bool,
}
impl Catalog {
    fn url(&self) -> String {
        format!(
            "{RELEASES}/desktop-{}-{}-{}/{}.zip",
            self.product, self.channel, self.artifact, self.sha256
        )
    }
}
fn verify(bytes: &[u8], key: &[u8], feed: &str, now: u64) -> Result<Catalog> {
    if bytes.len() > 8192 {
        return Err("Oversized desktop catalog".into());
    }
    let payload=engine_trust::verified_payload(bytes,key)?;
    let c: Catalog = serde_json::from_slice(&payload)?;
    if c.schema != "Waygate-Desktop/1"
        || format!("{}/{}/{}/{}", c.product, c.channel, c.platform, c.edition) != feed
        || c.sequence == 0
        || c.expires <= now
        || c.expires - now > 32 * 86400
        || c.artifact > c.sequence
        || c.artifact == 0
        || c.sha256.len() != 64
        || !c
            .sha256
            .bytes()
            .all(|b| b.is_ascii_hexdigit() && !b.is_ascii_uppercase())
        || c.size == 0
        || c.size > 384 << 20
        || c.build == 0
    {
        return Err("Expired or incompatible desktop catalog".into());
    }
    Ok(c)
}
fn atomic(path: &Path, bytes: &[u8]) -> Result<()> {
    let tmp = path.with_extension(format!("{}.tmp", stamp()));
    let mut file = File::create_new(&tmp)?;
    file.write_all(bytes)?;
    file.sync_all()?;
    drop(file);
    fs::rename(tmp, path)?;
    Ok(())
}

fn fetch(url: &str, package: bool) -> Result<ureq::Body> {
    let config = ureq::Agent::config_builder()
        .https_only(true)
        .max_redirects(0)
        .max_redirects_will_error(false)
        .timeout_connect(Some(Duration::from_secs(5)))
        .timeout_global(Some(Duration::from_secs(if package { 180 } else { 10 })))
        .build();
    let agent = ureq::Agent::new_with_config(config);
    let mut response = agent.get(url).call()?;
    if package && matches!(response.status().as_u16(), 301 | 302 | 303 | 307 | 308) {
        let target = response
            .headers()
            .get("Location")
            .ok_or("Missing GitHub redirect")?
            .to_str()?;
        if ![
            "https://release-assets.githubusercontent.com/",
            "https://objects.githubusercontent.com/",
        ]
        .iter()
        .any(|s| target.starts_with(s))
            || target.contains(['#', '\\'])
        {
            return Err("Untrusted package redirect".into());
        }
        response = agent.get(target).call()?;
    }
    if response.status() != 200 {
        return Err(format!("Update HTTP {}", response.status()).into());
    }
    Ok(response.into_body())
}

fn download(
    mut reader: impl Read,
    c: &Catalog,
    file: &Path,
    progress: &dyn Fn(u64, u64),
) -> Result<()> {
    let mut out = File::create_new(file)?;
    let mut hash = Sha256::new();
    let mut size = 0u64;
    let mut buf = [0; 65536];
    loop {
        let n = reader.read(&mut buf)?;
        if n == 0 {
            break;
        }
        size += n as u64;
        if size > c.size {
            return Err("Oversized update".into());
        }
        out.write_all(&buf[..n])?;
        hash.update(&buf[..n]);
        progress(size, c.size);
    }
    if size != c.size || format!("{:x}", hash.finalize()) != c.sha256 {
        return Err("Incomplete or corrupt update".into());
    }
    out.sync_all()?;
    Ok(())
}
struct Stage(PathBuf);
impl Drop for Stage {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
fn extract(dir: &Path, c: &Catalog) -> Result<String> {
    let exe = if c.product == "waygate" {
        "waygate".into()
    } else {
        format!("ReCaver-{}", c.edition)
    } + env::consts::EXE_SUFFIX;
    let package = dir.join("package.zip");
    let mut zip = zip::ZipArchive::new(File::open(&package)?)?;
    if zip.len() > 20 {
        return Err("Too many package entries".into());
    }
    let mut budget = 768u64 << 20;
    for i in 0..zip.len() {
        let entry = zip.by_index(i)?;
        let name = entry.name();
        if entry.is_symlink()
            || !(name == exe
                || (cfg!(windows) && c.product == "recaver" && name == "SDL3.dll")
                || (c.product=="recaver" && name==format!("{exe}{}",engine_trust::ID_SUFFIX))
                || (name.starts_with("LICENSE") && name.ends_with(".txt") && !name.contains('/')))
        {
            return Err("Unexpected package member".into());
        }
        crate::assets::safe_path(name)?;
        let mut out = File::create_new(dir.join(name))?;
        let n = io::copy(&mut entry.take(budget + 1), &mut out)?;
        budget = budget
            .checked_sub(n)
            .ok_or("Package expands beyond limit")?;
        out.sync_all()?;
    }
    drop(zip);
    let path = dir.join(&exe);
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        fs::set_permissions(&path, fs::Permissions::from_mode(0o755))?;
    }
    if c.product == "recaver" {
        if cfg!(windows) && !dir.join("SDL3.dll").is_file() {
            return Err("Missing SDL3.dll".into());
        }
        // The package is authenticated before extraction/exec. For new signed
        // identities verify both signed records and the exact installed bytes.
        let identity=crate::engines::identity(&path)?;
        let proof=engine_trust::official(&path,&identity)?;
        let detected=crate::engines::capabilities(&path)?;
        if detected.light!=(c.edition=="light") || detected.release_build!=Some(c.build)
            || detected.build.is_none_or(|n|n<engine_trust::MIN_OFFICIAL_BUILD) {
            return Err("Incorrect engine edition or absolute build".into());
        }
        if let Some(proof)=proof {
            if proof.channel!=c.channel {return Err("Update and engine identity channels differ".into());}
            crate::engines::verify_detected(&detected,&proof)?;
        }
        if crate::engines::identity(&path)?!=identity {return Err("Engine changed during update probe".into());}
    } else {
        let output = crate::library::engine_command(&path).arg("--version-json").output()?;
        let v: serde_json::Value = serde_json::from_slice(&output.stdout)?;
        if !output.status.success()
            || v["product"] != "waygate"
            || v["build"] != c.build
            || v["version"] != c.version
            || v["target"] != env!("WAYGATE_TARGET")
            || v["distribution"] != c.channel
        {
            return Err("Launcher identity mismatch".into());
        }
    }
    Ok(exe)
}

fn accept(dir: &Path, c: &Catalog) -> Result<()> {
    let record = dir.join(format!("{}.json", c.channel));
    if record.try_exists()? {
        let old: Catalog = serde_json::from_slice(&fs::read(&record)?)?;
        if old.sequence > c.sequence
            || (old.sequence == c.sequence && old != *c)
            || old.artifact > c.artifact
            || (old.artifact == c.artifact && old.sha256 != c.sha256)
        {
            return Err("Catalog rollback or sequence reuse".into());
        }
    }
    let floor = dir.join("floor");
    let previous = if floor.try_exists()? {
        fs::read_to_string(&floor)?.parse::<u64>()?
    } else {
        0
    };
    if c.build < previous {
        return Err("Build rollback rejected".into());
    }
    atomic(&record, &serde_json::to_vec(c)?)?;
    atomic(&floor, c.build.to_string().as_bytes())?;
    Ok(())
}

impl Library {
    pub fn manage_local(&mut self, path: &Path) -> Result<&'static str> {
        let source = path.canonicalize()?;
        let expected = crate::engines::identity(&source)?;
        let official=engine_trust::official(&source,&expected).ok().flatten();
        let stem=source.file_stem().and_then(|s|s.to_str()).unwrap_or("").to_ascii_lowercase();
        let light=official.as_ref().map(|m|m.light).unwrap_or_else(||if stem.contains("light"){true}else if stem.contains("nightly"){false}else{self.profile().light});
        let dir = self.root.join("engines");
        fs::create_dir_all(&dir)?;
        let tmp = dir.join(format!("pending-{}", stamp()));
        fs::create_dir(&tmp)?;
        let stage = Stage(tmp);
        let edition = if light { "light" } else { "nightly" };
        let name = format!("ReCaver-{edition}{}", env::consts::EXE_SUFFIX);
        let dest=stage.0.join(&name);
        fs::copy(&source,&dest)?;
        for companion in expected.companions.keys() {
            fs::copy(source.parent().unwrap().join(companion),stage.0.join(companion))?;
        }
        if official.is_some() {
            for suffix in [engine_trust::ID_SUFFIX,engine_trust::CATALOG_SUFFIX,engine_trust::PACKAGE_SUFFIX] {
                let from=engine_trust::sidecar(&source,suffix);
                if from.is_file(){fs::copy(from,engine_trust::sidecar(&dest,suffix))?;}
            }
        }
        if crate::engines::identity(&dest)?!=expected || (official.is_some() && engine_trust::official(&dest,&expected)?.is_none()) {
            return Err("Engine identity changed during installation".into());
        }
        let installed = dir.join(format!("{edition}-{}", stamp()));
        fs::rename(&stage.0, &installed)?;
        let mut updated = self.clone();
        updated.runtimes.external = false;
        updated.profiles[updated.selected].choose_engine(if light { crate::library::EngineProfile::Light } else { crate::library::EngineProfile::Nightly });
        if let Err(e) = updated.activate_engine(light as usize, installed.join(name)) {
            let _ = fs::remove_dir_all(&installed);
            return Err(e);
        }
        *self = updated;
        Ok("Installed a managed copy")
    }
    pub fn update(&mut self, launcher: bool, progress: &dyn Fn(u64, u64)) -> Result<&'static str> {
        self.update_checked(launcher, false, progress)
    }
    pub fn reinstall_engine(&mut self) -> Result<&'static str> {
        self.update_checked(false, true, &|_, _| {})
    }
    fn update_checked(&mut self, launcher: bool, force: bool, progress: &dyn Fn(u64, u64)) -> Result<&'static str> {
        if !launcher && self.runtimes.external {
            return Err("External engines are updated by their owner".into());
        }
        let i = self.profile().light as usize;
        let (product, edition) = if launcher {
            ("waygate", "launcher")
        } else {
            ("recaver", ["nightly", "light"][i])
        };
        let (channel, key): (&str, &[u8]) = if self.beta {
            ("beta", include_bytes!("../assets/trust/beta.der"))
        } else {
            ("stable", include_bytes!("../assets/trust/stable.der"))
        };
        let platform = format!("{}-{}", env::consts::OS, env::consts::ARCH);
        let feed = format!("{product}/{channel}/{platform}/{edition}");
        let dir = self
            .root
            .join("updates")
            .join(product)
            .join(&platform)
            .join(edition);
        fs::create_dir_all(&dir)?;
        let lock = File::options()
            .append(true)
            .create(true)
            .open(dir.join("lock"))?;
        lock.try_lock()?;
        let bytes = fetch(&format!("{PAGES}/{feed}/catalog"), false)?
            .with_config()
            .limit(8192)
            .read_to_vec()?;
        let c = verify(
            &bytes,
            key,
            &feed,
            SystemTime::now().duration_since(UNIX_EPOCH)?.as_secs(),
        )?;
        accept(&dir, &c)?;
        if c.withdrawn {
            return Ok("Release withdrawn");
        }
        if launcher && c.build <= env!("WAYGATE_BUILD").parse::<u64>()? {
            return Ok("Waygate is current");
        }
        if !launcher && !force
            && !self.runtimes.external
            && self.runtimes.managed[i].is_file()
            && self.runtimes.managed[i]
                .parent()
                .and_then(Path::file_name)
                .is_some_and(|s| s.to_string_lossy().starts_with(&c.sha256))
            && (!cfg!(windows) || self.runtimes.managed[i].with_file_name("SDL3.dll").is_file())
            && self.verified_engine_capabilities(i == 1).is_ok()
        {
            return Ok("Engine is current");
        }
        self.stage_package(&dir, &c, fetch(&c.url(), true)?.as_reader(), progress, Some(&bytes))
    }
    fn stage_package(
        &mut self,
        dir: &Path,
        c: &Catalog,
        reader: impl Read,
        progress: &dyn Fn(u64, u64),
        signed_catalog: Option<&[u8]>,
    ) -> Result<&'static str> {
        // Authenticate the catalog at this boundary as well as at discovery,
        // before any staged executable can be probed.
        if let Some(envelope)=signed_catalog {
            let feed=format!("{}/{}/{}/{}",c.product,c.channel,c.platform,c.edition);
            let authenticated=verify(envelope,engine_trust::public_key(&c.channel)?,&feed,
                SystemTime::now().duration_since(UNIX_EPOCH)?.as_secs())?;
            if &authenticated!=c || c.withdrawn {return Err("Update catalog identity changed".into());}
        } else if !cfg!(test) {
            return Err("Missing authenticated update catalog".into());
        }
        let launcher = c.product == "waygate";
        let i = (c.edition == "light") as usize;
        let tmp = dir.join(format!("pending-{}", stamp()));
        fs::create_dir(&tmp)?;
        let stage = Stage(tmp);
        download(reader, c, &stage.0.join("package.zip"), progress)?;
        let name = extract(&stage.0, c)?;
        let path=stage.0.join(&name);
        let package=stage.0.join("package.zip");
        if !launcher && !engine_trust::sidecar(&path,engine_trust::ID_SUFFIX).is_file() {
            if let Some(envelope)=signed_catalog {
                fs::write(engine_trust::sidecar(&path,engine_trust::CATALOG_SUFFIX),envelope)?;
                fs::rename(&package,engine_trust::sidecar(&path,engine_trust::PACKAGE_SUFFIX))?;
                let identity=crate::engines::identity(&path)?;
                if engine_trust::official(&path,&identity)?.is_none() {
                    return Err("Historical engine authentication proof missing".into());
                }
            } else {
                fs::remove_file(package)?; // unsigned test fixture only; never grants official trust
            }
        } else {fs::remove_file(package)?;}
        let target = dir.join(format!("{}-{}", c.sha256, stamp()));
        fs::rename(&stage.0, &target)?;
        let exe = target.join(name);
        if launcher {
            let current = env::current_exe()?;
            if current.file_name() != exe.file_name() {
                return Err("Self-update requires the standard Waygate filename".into());
            }
            crate::library::engine_command(&exe)
                .arg("--replace-waygate")
                .arg(current)
                .spawn()?;
            return Ok("Update ready · close Waygate within two minutes to finish");
        }
        if let Err(e) = self.activate_engine(i, exe) {
            let _ = fs::remove_dir_all(&target);
            return Err(e);
        }
        Ok("Managed engine installed")
    }
    fn activate_engine(&mut self, i: usize, exe: PathBuf) -> Result<&'static str> {
        let identity = crate::engines::identity(&exe)?;
        let old = std::mem::replace(&mut self.runtimes.managed[i], exe);
        let old_identity = self.runtimes.managed_identity[i].replace(identity);
        if let Err(e) = self.save() {
            self.runtimes.managed[i] = old;
            self.runtimes.managed_identity[i] = old_identity;
            return Err(e);
        }
        Ok("Managed engine installed")
    }
}

pub fn session(root: &Path) -> Result<File> {
    let lock = File::options()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .open(root.join("launcher.lock"))?;
    lock.try_lock_shared()?;
    Ok(lock)
}

pub fn replace(root: &Path, dest: &Path) -> Result<()> {
    let source = env::current_exe()?.canonicalize()?;
    if !source.starts_with(root.join("updates/waygate").canonicalize()?)
        || !dest.is_absolute()
        || source.file_name() != dest.file_name()
        || !dest.symlink_metadata()?.is_file()
        || dest.canonicalize()? == source
    {
        return Err("Invalid Waygate replacement".into());
    }
    let lock = File::options()
        .read(true)
        .write(true)
        .open(root.join("launcher.lock"))?;
    let until = std::time::Instant::now() + Duration::from_secs(120);
    while lock.try_lock().is_err() {
        if std::time::Instant::now() > until {
            return Err("Waygate still running".into());
        }
        std::thread::sleep(Duration::from_millis(250));
    }
    install_launcher(&source, dest, lock)
}

fn install_launcher(source: &Path, dest: &Path, lock: File) -> Result<()> {
    let tmp = dest.with_extension(format!("{}.new", stamp()));
    let backup = dest.with_extension(format!("{}.previous", stamp()));
    fs::copy(source, &tmp)?;
    File::options().write(true).open(&tmp)?.sync_all()?;
    fs::hard_link(dest, &backup)?;
    let mut attempts = 0;
    while let Err(e) = fs::rename(&tmp, dest) {
        attempts += 1;
        if attempts > 30 {
            let _ = fs::remove_file(&tmp);
            let _ = fs::remove_file(&backup);
            return Err(e.into());
        }
        std::thread::sleep(Duration::from_millis(200));
    }
    if !crate::library::engine_command(dest)
        .arg("--version-json")
        .output()
        .is_ok_and(|o| o.status.success())
    {
        fs::rename(backup, dest)?;
        return Err("Launcher restored after failed startup check".into());
    }
    drop(lock);
    if let Err(e) = crate::library::engine_command(dest).spawn() {
        fs::rename(backup, dest)?;
        return Err(e.into());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    fn fixture() -> Catalog {
        Catalog {
            schema: "Waygate-Desktop/1".into(),
            product: "recaver".into(),
            channel: "beta".into(),
            platform: "linux-x86_64".into(),
            edition: "nightly".into(),
            sequence: 2,
            expires: 200,
            artifact: 1,
            build: 35,
            version: "test".into(),
            size: 3,
            sha256: format!("{:x}", Sha256::digest(b"abc")),
            withdrawn: false,
        }
    }
    fn scratch() -> Result<Stage> {
        let stage = Stage(env::temp_dir().join(format!("waygate-qa-{}", stamp())));
        fs::create_dir(&stage.0)?;
        Ok(stage)
    }
    #[test]
    fn interrupted_or_changed_package_never_activates() -> Result<()> {
        let dir = scratch()?;
        let c = fixture();
        for bad in [b"ab".as_slice(), b"bad", b"abcd"] {
            let tmp = dir.0.join(format!("{}", stamp()));
            fs::create_dir(&tmp)?;
            let stage = Stage(tmp.clone());
            assert!(download(bad, &c, &tmp.join("package.zip"), &|_, _| {}).is_err());
            drop(stage);
            assert!(!tmp.exists());
        }
        download(&b"abc"[..], &c, &dir.0.join("ok"), &|_, _| {})?;
        Ok(())
    }
    #[cfg(target_os = "linux")]
    #[test]
    fn install_then_recover() -> Result<()> {
        let dir = scratch()?;
        let mut lib = Library {
            root: dir.0.clone(),
            profiles: vec![Default::default()],
            ..Default::default()
        };
        let mut zip = zip::ZipWriter::new(io::Cursor::new(Vec::new()));
        zip.start_file("ReCaver-nightly", zip::write::SimpleFileOptions::default())?;
        zip.write_all(
            br#"#!/bin/sh
echo '{"variant":"nightly","explicitMods":true,"rcsp":1,"absoluteBuild":4754,"build":"ReCaver 1.3 build35 (absolute 4754, fixture)"}'
"#,
        )?;
        let data = zip.finish()?.into_inner();
        let mut c = fixture();
        c.size = data.len() as u64;
        c.sha256 = format!("{:x}", Sha256::digest(&data));
        lib.stage_package(&dir.0, &c, &data[..], &|_, _| {}, None)?;
        let active = lib.engine(false).to_owned();
        assert!(active.is_file());
        let saved = fs::read(dir.0.join("library.json"))?;
        assert!(
            lib.stage_package(&dir.0, &c, &data[..42], &|_, _| {}, None)
                .is_err()
        );
        assert_eq!(active, lib.engine(false));
        assert_eq!(fs::read(dir.0.join("library.json"))?, saved);
        Ok(())
    }
    #[cfg(target_os="linux")]
    #[test]
    fn signed_historical_install_retains_offline_proof_and_launches()->Result<()> {
        let Some(fixture)=std::env::var_os("WAYGATE_HISTORICAL_FIXTURE") else{return Ok(());};
        let fixture=PathBuf::from(fixture);
        let dir=scratch()?;
        let mut lib=Library{root:dir.0.clone(),profiles:vec![Default::default()],..Default::default()};
        if let Some(assets)=std::env::var_os("WAYGATE_OFFICIAL_ASSETS"){lib.assets=PathBuf::from(assets);}
        for edition in ["nightly","light"] {
            let bytes=fs::read(fixture.join(format!("{edition}.catalog")))?;
            let feed=format!("recaver/stable/linux-x86_64/{edition}");
            let c=verify(&bytes,engine_trust::public_key("stable")?,&feed,SystemTime::now().duration_since(UNIX_EPOCH)?.as_secs())?;
            lib.profiles[0].choose_engine(if edition=="light"{crate::library::EngineProfile::Light}else{crate::library::EngineProfile::Nightly});
            lib.stage_package(&dir.0,&c,File::open(fixture.join(format!("{edition}.zip")))?,&|_,_|{},Some(&bytes))?;
            let light=edition=="light";
            let path=lib.engine(light);
            assert!(engine_trust::sidecar(path,engine_trust::CATALOG_SUFFIX).is_file());
            assert!(engine_trust::sidecar(path,engine_trust::PACKAGE_SUFFIX).is_file());
            assert!(lib.verified_engine_capabilities(light).is_ok());
            assert_eq!(lib.selected_engine_trust_label(light)?,"Official Aevora signature");
            assert!(lib.launch_engine_identity(light)?.1.is_none());
            if !lib.assets.as_os_str().is_empty(){
                let (_tx,rx)=std::sync::mpsc::channel();
                let outcome=lib.launch(true,|event|{
                    assert!(!matches!(event,crate::library::LaunchStatus::EngineTrustWarning(_)));
                    if let crate::library::LaunchStatus::Message(m)=event {println!("{edition}: {m}");}
                },rx)?;
                assert_eq!(outcome,crate::library::LaunchOutcome::Closed);
            }
        }
        Ok(())
    }
    #[cfg(unix)]
    #[test]
    fn launcher_rollback_restores_original() -> Result<()> {
        use std::os::unix::fs::PermissionsExt;
        let dir = scratch()?;
        let dest = dir.0.join("waygate");
        let source = dir.0.join("new");
        fs::write(&dest, b"prior launcher")?;
        fs::write(&source, b"#!/bin/sh\nexit 2\n")?;
        fs::set_permissions(&source, fs::Permissions::from_mode(0o755))?;
        let lock = File::create(dir.0.join("lock"))?;
        assert!(install_launcher(&source, &dest, lock).is_err());
        assert_eq!(fs::read(dest)?, b"prior launcher");
        Ok(())
    }

    #[test]
    fn reject_replay_and_equivocation() -> Result<()> {
        let dir = scratch()?;
        let mut c = fixture();
        accept(&dir.0, &c)?;
        accept(&dir.0, &c)?;
        c.sequence = 1;
        assert!(accept(&dir.0, &c).is_err());
        c.sequence = 2;
        c.version = "changed".into();
        assert!(accept(&dir.0, &c).is_err());
        c.sequence = 3;
        c.build = 1;
        assert!(accept(&dir.0, &c).is_err());
        c.channel = "stable".into();
        assert!(accept(&dir.0, &c).is_err());
        Ok(())
    }
    #[cfg(unix)]
    #[test]
    fn signature_and_scope() -> Result<()> {
        let dir = scratch()?;
        let key = dir.0.join("key");
        let payload = dir.0.join("payload");
        fs::write(&payload, serde_json::to_vec(&fixture())?)?;
        assert!(
            std::process::Command::new("openssl")
                .args(["genrsa", "-out"])
                .arg(&key)
                .arg("2048")
                .output()?
                .status
                .success()
        );
        let public = std::process::Command::new("openssl")
            .args(["rsa", "-in"])
            .arg(&key)
            .args(["-RSAPublicKey_out", "-outform", "DER"])
            .output()?
            .stdout;
        let sig = std::process::Command::new("openssl")
            .args(["dgst", "-sha256", "-sign"])
            .arg(&key)
            .arg(&payload)
            .output()?
            .stdout;
        let mut envelope = format!(
            "{}\n{}\n",
            STANDARD.encode(fs::read(payload)?),
            STANDARD.encode(sig)
        )
        .into_bytes();
        let feed = "recaver/beta/linux-x86_64/nightly";
        assert_eq!(verify(&envelope, &public, feed, 100)?, fixture());
        assert!(verify(&envelope, &public, feed, 200).is_err());
        assert!(
            verify(
                &envelope,
                &public,
                "waygate/beta/linux-x86_64/launcher",
                100
            )
            .is_err()
        );
        assert!(
            verify(
                &envelope,
                include_bytes!("../assets/trust/beta.der"),
                feed,
                100
            )
            .is_err()
        );
        envelope[1] = b'A';
        assert!(verify(&envelope, &public, feed, 100).is_err());
        Ok(())
    }
}
