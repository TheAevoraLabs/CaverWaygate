// SPDX-License-Identifier: GPL-3.0-only
//! Offline authenticity verification. The signed channel root proves identity;
//! a user approval is a separate, exact-file decision, never a release signature.
use crate::{engines::EngineIdentity, library::{Result, stamp}};
use base64::{Engine, engine::general_purpose::STANDARD};
use ring::signature::{RSA_PKCS1_2048_8192_SHA256, UnparsedPublicKey};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{collections::{BTreeMap, HashSet}, fs::{self, File}, io::{Read, Seek, SeekFrom, Write}, path::{Path, PathBuf}};

pub(crate) const MIN_OFFICIAL_BUILD: u64 = 4670; // first qualified 1.1 Windows/RCSP generation
const LIMIT: u64 = 16384;
const ZIP_LIMIT: u64 = 384 << 20;
pub(crate) fn public_key(channel: &str) -> Result<&'static [u8]> {
    match channel {
        "stable" => Ok(include_bytes!("../assets/trust/stable.der")),
        "beta" => Ok(include_bytes!("../assets/trust/beta.der")),
        _ => Err("Unknown Aevora signing channel".into()),
    }
}
pub(crate) fn verified_payload(bytes: &[u8], key: &[u8]) -> Result<Vec<u8>> {
    if bytes.len() as u64 > LIMIT { return Err("Oversized signed envelope".into()); }
    let mut lines = bytes.split(|b| *b == b'\n');
    let body = STANDARD.decode(lines.next().ok_or("Missing signed payload")?)?;
    let sig = STANDARD.decode(lines.next().ok_or("Missing signature")?)?;
    if lines.next() != Some(&[][..]) || lines.next().is_some() {
        return Err("Malformed signed envelope".into());
    }
    UnparsedPublicKey::new(&RSA_PKCS1_2048_8192_SHA256, key)
        .verify(&body, &sig).map_err(|_| "Invalid Aevora signature")?;
    Ok(body)
}
fn read_bounded(path: &Path) -> Result<Vec<u8>> {
    let mut bytes=Vec::new();
    File::open(path)?.take(LIMIT+1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 > LIMIT { return Err("Oversized engine identity".into()); }
    Ok(bytes)
}
pub(crate) fn sidecar(path: &Path, suffix: &str) -> PathBuf {
    let mut name=path.as_os_str().to_os_string();
    name.push(suffix);
    PathBuf::from(name)
}
pub(crate) const ID_SUFFIX: &str = ".aevora-engine";
pub(crate) const CATALOG_SUFFIX: &str = ".aevora-catalog";
pub(crate) const PACKAGE_SUFFIX: &str = ".aevora-package.zip";

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all="camelCase")]
pub(crate) struct Capabilities {
    pub rcsp: u64,
    pub explicit_mods: bool,
    #[serde(default)]
    pub native_mod_preflight: bool,
    #[serde(default)]
    pub startup_v1: bool,
    #[serde(default)]
    pub aegis_policy_v1: bool,
}
impl Capabilities {
    pub(crate) fn compatible(&self) -> bool { self.rcsp == 1 && self.explicit_mods }
}
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(rename_all="camelCase")]
pub(crate) struct Manifest {
    pub schema: String,
    pub product: String,
    pub channel: String,
    pub edition: String,
    pub platform: String,
    pub architecture: String,
    pub absolute_build: u64,
    pub release_build: u64,
    pub build_description: String,
    pub capabilities: Capabilities,
    pub executable_sha256: String,
    pub companions: BTreeMap<String,String>,
}
#[derive(Debug, Clone)]
pub(crate) struct Official {
    pub channel: String,
    pub light: bool,
    pub build: Option<u64>,
    pub release_build: u64,
    pub description: Option<String>,
    pub capabilities: Option<Capabilities>, // historical signed ZIP proof predates signed capability metadata
}
fn digest(reader: &mut impl Read) -> Result<String> {
    let mut h=Sha256::new();
    std::io::copy(reader,&mut h)?;
    Ok(format!("{:x}", h.finalize()))
}
fn hex_sha(s: &str) -> bool { s.len()==64 && s.bytes().all(|b| b.is_ascii_digit() || matches!(b,b'a'..=b'f')) }
pub(crate) fn build_number(description: &str) -> Option<u64> {
    // Old published builds carry the number in their genuine BuildInfo description.
    let part=description.split_once("(absolute ")?.1;
    let number=part.split_once(',')?.0;
    if number.is_empty() || !number.bytes().all(|b| b.is_ascii_digit()) { return None; }
    number.parse().ok()
}
pub(crate) fn release_build(description:&str)->Option<u64>{
    let (_,rest)=description.split_once(" build")?;
    let number=rest.split_once(" (absolute ")?.0;
    if number.is_empty() || !number.bytes().all(|b|b.is_ascii_digit()){return None;}
    number.parse().ok()
}
fn edition(v: &str) -> Result<bool> {
    match v {"light"=>Ok(true),"nightly"=>Ok(false),_=>Err("Unknown signed engine edition".into())}
}
fn validate_manifest(m: Manifest, identity: &EngineIdentity, channel: &str,
                     platform: &str, architecture: &str) -> Result<Official> {
    if m.schema!="Aevora-Engine/1" || m.product!="recaver" || m.channel!=channel
        || m.platform!=platform || m.architecture!=architecture
        || m.absolute_build<MIN_OFFICIAL_BUILD || !m.capabilities.compatible()
        || build_number(&m.build_description)!=Some(m.absolute_build)
        || release_build(&m.build_description)!=Some(m.release_build) || m.release_build==0 {
        return Err("Signed engine identity is incompatible with this launcher/platform".into());
    }
    if !hex_sha(&m.executable_sha256) || m.companions.values().any(|s| !hex_sha(s))
        || m.executable_sha256!=identity.executable || m.companions!=identity.companions {
        return Err("Signed executable or companion identity does not match installed bytes".into());
    }
    if platform=="windows" && !m.companions.contains_key("sdl3.dll") {
        return Err("Signed Windows engine lacks SDL3.dll binding".into());
    }
    Ok(Official {channel:m.channel.clone(),light: edition(&m.edition)?,build:Some(m.absolute_build),release_build:m.release_build,
        description:Some(m.build_description),capabilities:Some(m.capabilities)})
}
fn manifest_with_keys(bytes: &[u8], identity: &EngineIdentity, platform: &str,
                      arch: &str, keys: &[(&str,&[u8])]) -> Result<Official> {
    for (channel,key) in keys {
        if let Ok(payload)=verified_payload(bytes,key) {
            return validate_manifest(serde_json::from_slice(&payload)?,identity,channel,platform,arch);
        }
    }
    Err("Invalid engine identity signature".into())
}

#[cfg(test)]
thread_local! {
    static TEST_PIN: std::cell::RefCell<Option<Vec<u8>>> = const { std::cell::RefCell::new(None) };
}
fn with_channel_keys<T>(op:impl FnOnce(&[(&str,&[u8])])->Result<T>)->Result<T>{
    #[cfg(test)]
    if let Some(result)=TEST_PIN.with(|pin|pin.borrow().as_ref().map(|key|key.clone())) {
        return op(&[("beta",&result)]);
    }
    op(&[("stable",public_key("stable")?),("beta",public_key("beta")?)])
}
pub(crate) fn verify_manifest(path: &Path, identity: &EngineIdentity) -> Result<Official> {
    let bytes=read_bounded(&sidecar(path,ID_SUFFIX))?;
    with_channel_keys(|keys|manifest_with_keys(&bytes,identity,std::env::consts::OS,std::env::consts::ARCH,keys))
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct HistoricalCatalog {
    schema:String, product:String, channel:String, platform:String, edition:String,
    sequence:u64, expires:u64, artifact:u64, build:u64, version:String, size:u64, sha256:String, withdrawn:bool,
}
fn verify_zip_members(mut zip_file: File, c: &HistoricalCatalog, identity: &EngineIdentity, windows: bool) -> Result<()> {
    if c.size==0 || c.size>ZIP_LIMIT || zip_file.metadata()?.len()!=c.size
        || digest(&mut zip_file)?!=c.sha256 {
        return Err("Historical signed package does not match catalog".into());
    }
    zip_file.seek(SeekFrom::Start(0))?;
    let mut zip=zip::ZipArchive::new(zip_file)?;
    let exe=format!("ReCaver-{}{}",c.edition,if windows {".exe"} else {""});
    if zip.len()>20 { return Err("Oversized historical package directory".into()); }
    let mut seen=HashSet::new();
    let mut found_exe=None;
    let mut companions=BTreeMap::new();
    let mut budget=768u64<<20;
    for i in 0..zip.len() {
        let mut member=zip.by_index(i)?;
        let name=member.name().to_owned();
        if !seen.insert(name.clone()) || member.is_symlink() || member.is_dir()
            || name.contains(['/', '\\']) || member.size()>budget {
            return Err("Invalid historical package member".into());
        }
        budget-=member.size();
        if name==exe {
            found_exe=Some(digest(&mut member)?);
        } else if windows && name=="SDL3.dll" {
            companions.insert("sdl3.dll".into(),digest(&mut member)?);
        } else if !(name.starts_with("LICENSE") && name.ends_with(".txt") || name==format!("{exe}{ID_SUFFIX}")) {
            return Err("Unexpected historical package companion".into());
        }
    }
    if found_exe.as_deref()!=Some(&identity.executable) || companions!=identity.companions
        || (windows && !companions.contains_key("sdl3.dll")) {
        return Err("Installed engine/companions differ from the authenticated ZIP".into());
    }
    Ok(())
}
fn historical_with_keys(catalog: &[u8], zip: File, identity: &EngineIdentity, platform: &str,
                        arch: &str, keys: &[(&str,&[u8])]) -> Result<Official> {
    for (channel,key) in keys {
        if let Ok(payload)=verified_payload(catalog,key) {
            let c: HistoricalCatalog=serde_json::from_slice(&payload)?;
            // Expiry limits update discovery, not proof of immutable historical artifact bytes.
            // This is not update authorization and never changes rollback floors.
            if c.schema!="Waygate-Desktop/1" || c.product!="recaver" || c.channel!=*channel
                || c.platform!=format!("{platform}-{arch}") || c.withdrawn || !hex_sha(&c.sha256)
                || c.sequence==0 || c.artifact==0 || c.artifact>c.sequence || c.expires==0
                || c.version.is_empty() || c.build==0 {
                return Err("Historical catalog is not an authorized compatible engine artifact".into());
            }
            let light=edition(&c.edition)?;
            verify_zip_members(zip,&c,identity,platform=="windows")?;
            return Ok(Official {channel:c.channel.clone(),light,build:None,release_build:c.build,description:None,capabilities:None});
        }
    }
    Err("Invalid historical catalog signature".into())
}
pub(crate) fn official(path: &Path, identity: &EngineIdentity) -> Result<Option<Official>> {
    let canonical=path.canonicalize()?;
    let path=canonical.as_path();
    if sidecar(path,ID_SUFFIX).try_exists()? {
        return verify_manifest(path,identity).map(Some);
    }
    let catalog=sidecar(path,CATALOG_SUFFIX);
    let package=sidecar(path,PACKAGE_SUFFIX);
    if catalog.try_exists()? || package.try_exists()? {
        let bytes=read_bounded(&catalog)?;
        let file=File::open(package)?;
        return with_channel_keys(|keys|historical_with_keys(&bytes,file,identity,std::env::consts::OS,std::env::consts::ARCH,keys)).map(Some);
    }
    Ok(None)
}
#[derive(Serialize, Deserialize, PartialEq, Eq)]
struct ManualApproval {
    path:PathBuf,
    light:bool,
    target:String,
    identity:EngineIdentity,
}
fn approval(root: &Path, path: &Path, light: bool, identity: &EngineIdentity) -> Result<(PathBuf,Vec<u8>)> {
    let bytes=serde_json::to_vec(&ManualApproval {path:path.canonicalize()?,light,
        target:env!("WAYGATE_TARGET").into(),identity:identity.clone()})?;
    let name=format!("{:x}.json",Sha256::digest(&bytes));
    Ok((root.join("engine-trust-v1").join(name),bytes))
}
pub(crate) fn manually_approved(root:&Path,path:&Path,light:bool,identity:&EngineIdentity)->Result<bool>{
    let (record,expected)=approval(root,path,light,identity)?;
    match File::open(&record) {
        Ok(file)=>{
            let mut bytes=Vec::new();
            file.take(expected.len() as u64+1).read_to_end(&mut bytes)?;
            Ok(bytes==expected)
        }
        Err(e) if e.kind()==std::io::ErrorKind::NotFound=>Ok(false),
        Err(e)=>Err(e.into()),
    }
}
pub(crate) fn remember_manual(root:&Path,path:&Path,light:bool,identity:&EngineIdentity)->Result<()>{
    let (record,bytes)=approval(root,path,light,identity)?;
    fs::create_dir_all(record.parent().ok_or("Missing trust directory")?)?;
    if manually_approved(root,path,light,identity)? {return Ok(());}
    let temp=record.with_extension(format!("{}.tmp",stamp()));
    let result=(||->Result<()>{
        let mut file=File::create_new(&temp)?;
        file.write_all(&bytes)?;
        file.sync_all()?;
        drop(file);
        fs::rename(&temp,&record)?;
        Ok(())
    })();
    if result.is_err(){let _=fs::remove_file(temp);}
    result
}

#[cfg(all(test,unix))]
mod tests {
    use super::*;
    use crate::library::{Library,Profile};
    use std::{os::unix::fs::PermissionsExt,process::Command};
    struct Scratch(PathBuf);
    impl Drop for Scratch {fn drop(&mut self){let _=fs::remove_dir_all(&self.0);}}
    impl Scratch {
        fn new()->Result<Self>{
            let path=std::env::temp_dir().join(format!("engine-trust-test-{}-{}",std::process::id(),stamp()));
            fs::create_dir(&path)?;Ok(Self(path))
        }
    }
    fn key(root:&Path)->Result<(PathBuf,Vec<u8>)>{
        let path=root.join("test-only.key");
        assert!(Command::new("openssl").args(["genrsa","-out"]).arg(&path).arg("2048").output()?.status.success());
        let out=Command::new("openssl").args(["rsa","-in"]).arg(&path).args(["-RSAPublicKey_out","-outform","DER"]).output()?;
        assert!(out.status.success());Ok((path,out.stdout))
    }
    fn sign<T:Serialize>(root:&Path,key:&Path,value:&T)->Result<Vec<u8>>{
        let payload=serde_json::to_vec(value)?;
        let path=root.join("payload");
        fs::write(&path,&payload)?;
        let out=Command::new("openssl").args(["dgst","-sha256","-sign"]).arg(key).arg(path).output()?;
        assert!(out.status.success());
        Ok(format!("{}\n{}\n",STANDARD.encode(payload),STANDARD.encode(out.stdout)).into_bytes())
    }
    fn manifest(identity:&EngineIdentity,build:u64,platform:&str)->Manifest{
        Manifest{schema:"Aevora-Engine/1".into(),product:"recaver".into(),channel:"beta".into(),
            edition:"nightly".into(),platform:platform.into(),architecture:"x86_64".into(),
            absolute_build:build,release_build:if build>4754{36}else{35},
            build_description:format!("ReCaver {} build{} (absolute {build}, fixture)",if build>4754{"1.4"}else{"1.3"},if build>4754{36}else{35}),
            capabilities:Capabilities{rcsp:1,explicit_mods:true,native_mod_preflight:false,startup_v1:false,aegis_policy_v1:false},
            executable_sha256:identity.executable.clone(),companions:identity.companions.clone()}
    }
    fn binary(root:&Path,build:u64)->Result<PathBuf>{
        // Real host ELF rather than a shell claiming to be an official engine.
        let src=root.join("fixture.c");
        let version=if build>4754{"1.4"}else{"1.3"};
        let release=if build>4754{36}else{35};
        fs::write(&src,format!(r#"#include <stdio.h>
#include <string.h>
int main(int argc,char **argv) {{
  if (argc>1 && !strcmp(argv[1],"--capabilities-json")) {{
    FILE *f=fopen("probe-ran","w"); if(f) fclose(f);
    puts("{{\"rcsp\":1,\"variant\":\"nightly\",\"explicitMods\":true,\"nativeModPreflight\":false,\"startupV1\":false,\"absoluteBuild\":{build},\"build\":\"ReCaver {version} build{release} (absolute {build}, fixture)\",\"platform\":\"linux\",\"architecture\":\"x86_64\"}}");
    return 0;
  }}
  fputs("[Renderer] Active backend vulkan\n",stderr); fflush(stderr);
  puts("RCSP/1 hello"); puts("RCSP/1 ready"); fflush(stdout);
  int c; while((c=getchar())!=EOF){{if(c=='?'){{puts("RCSP/1 pong");fflush(stdout);}}else if(c=='Q')return 0;}}
  return 0;
}}
"#))?;
        let exe=root.join("ReCaver-nightly");
        assert!(Command::new("cc").args(["-O2"]).arg(src).arg("-o").arg(&exe).status()?.success());
        Ok(exe)
    }
    fn fake_identity(hash:String,companions:BTreeMap<String,String>)->EngineIdentity{
        serde_json::from_value(serde_json::json!({"executable":hash,"companion":companions.get("sdl3.dll"),"companions":companions})).unwrap()
    }
    struct PinGuard;
    impl Drop for PinGuard {fn drop(&mut self){TEST_PIN.with(|p|*p.borrow_mut()=None);}}
    #[test]
    fn actual_signed_update_and_manual_persistence_no_probe_before_consent()->Result<()>{
        let s=Scratch::new()?;
        let (privkey,pubkey)=key(&s.0)?;
        TEST_PIN.with(|p|*p.borrow_mut()=Some(pubkey));
        let _pin=PinGuard;
        let dir=s.0.join("engine");fs::create_dir(&dir)?;
        let root=s.0.join("library");fs::create_dir(&root)?;
        let assets=root.join("assets");fs::create_dir(&assets)?;
        fs::write(assets.join("menu.scene"),b"scene")?;
        fs::write(assets.join("gamedata.gdata"),b"")?;
        let exe=binary(&dir,4754)?;
        let marker=dir.join("probe-ran");
        let mut lib=Library {root:root.clone(),assets,profiles:vec![Profile::default()],..Default::default()};
        lib.register(&exe)?;
        assert!(!marker.exists(),"registration must not execute unknown code");
        assert!(lib.inspect_selected_engine(false).is_err());
        assert!(!marker.exists(),"Verify cannot probe an unapproved binary");
        let first=crate::engines::identity(&exe)?;
        fs::write(sidecar(&exe,ID_SUFFIX),sign(&s.0,&privkey,&manifest(&first,4754,"linux"))?)?;
        assert!(lib.launch_engine_identity(false)?.1.is_none());
        assert!(lib.verified_engine_capabilities(false).is_ok());
        assert!(marker.exists());
        fs::remove_file(&marker)?;

        let exe=binary(&dir,4800)?;
        let newer=crate::engines::identity(&exe)?;
        assert_ne!(first,newer);
        fs::write(sidecar(&exe,ID_SUFFIX),sign(&s.0,&privkey,&manifest(&newer,4800,"linux"))?)?;
        // Same registered path and stale previous hash; exact newer signed copy launches without a warning.
        assert!(lib.launch_engine_identity(false)?.1.is_none());
        assert!(lib.verified_engine_capabilities(false).is_ok());
        fs::remove_file(&marker)?;
        let (tx,rx)=std::sync::mpsc::channel();
        let outcome=lib.launch(true,|event|{
            assert!(!matches!(event,crate::library::LaunchStatus::EngineTrustWarning(_)));
            if let crate::library::LaunchStatus::Message(m)=event {if m=="pong"{let _=tx.send(crate::library::SessionCommand::Stop);}}
        },rx)?;
        assert_eq!(outcome,crate::library::LaunchOutcome::Closed);
        fs::remove_file(&marker)?;
        let mut inconsistent=manifest(&newer,4800,"linux");
        inconsistent.capabilities.native_mod_preflight=true;
        fs::write(sidecar(&exe,ID_SUFFIX),sign(&s.0,&privkey,&inconsistent)?)?;
        assert!(lib.verified_engine_capabilities(false).is_err(),"signed capability contradictions are not accepted");
        fs::remove_file(&marker)?;
        fs::write(sidecar(&exe,ID_SUFFIX),sign(&s.0,&privkey,&manifest(&newer,4800,"linux"))?)?;

        // Tampered binary, companion replacement, corrupted signature: never probe automatically.
        let original=fs::read(&exe)?;
        fs::OpenOptions::new().append(true).open(&exe)?.write_all(b"alteration")?;
        assert!(lib.launch_engine_identity(false)?.1.is_some());
        assert!(lib.verified_engine_capabilities(false).is_err());
        assert!(!marker.exists());
        fs::write(&exe,original)?;
        fs::write(dir.join("libextra.so"),b"unlisted")?;
        assert!(lib.launch_engine_identity(false)?.1.is_some());
        assert!(lib.verified_engine_capabilities(false).is_err());
        assert!(!marker.exists());
        fs::remove_file(dir.join("libextra.so"))?;
        fs::write(sidecar(&exe,ID_SUFFIX),b"corrupt signature")?;
        assert!(lib.launch_engine_identity(false)?.1.is_some());
        assert!(lib.verified_engine_capabilities(false).is_err());
        assert!(!marker.exists());

        // A user can persist manual trust for this exact snapshot, without making it official.
        let (manual,_)=lib.launch_engine_identity(false)?;
        lib.remember_selected_engine(false,&manual)?;
        assert!(official(&exe,&manual).is_err());
        let registration=fs::read(root.join("library.json"))?;
        let mut reopened:Library=serde_json::from_slice(&registration)?;
        reopened.root=root.clone();reopened.saved_registration=Some(registration);
        assert!(reopened.launch_engine_identity(false)?.1.is_none());
        assert!(reopened.verified_engine_capabilities(false).is_ok());
        fs::remove_file(&marker)?;
        fs::write(dir.join("libextra.so"),b"changed")?;
        assert!(reopened.launch_engine_identity(false)?.1.is_some());
        assert!(reopened.verified_engine_capabilities(false).is_err());
        assert!(!marker.exists());
        Ok(())
    }

    #[test]
    fn windows_metadata_and_companions_protocol_and_signature_scope()->Result<()>{
        let s=Scratch::new()?;let (privkey,pubkey)=key(&s.0)?;
        let mut dll=BTreeMap::new();dll.insert("sdl3.dll".into(),format!("{:x}",Sha256::digest(b"real dll")));
        let id=fake_identity(format!("{:x}",Sha256::digest(b"real exe")),dll);
        let m=manifest(&id,4752,"windows");
        let env=sign(&s.0,&privkey,&m)?;
        assert!(manifest_with_keys(&env,&id,"windows","x86_64",&[("beta",&pubkey)]).is_ok());
        assert!(manifest_with_keys(&env,&id,"linux","x86_64",&[("beta",&pubkey)]).is_err());
        assert!(manifest_with_keys(&env,&id,"windows","aarch64",&[("beta",&pubkey)]).is_err());
        assert!(manifest_with_keys(&env,&id,"windows","x86_64",&[("stable",&pubkey)]).is_err());
        assert!(manifest_with_keys(&env,&id,"windows","x86_64",&[("beta",public_key("beta")?)]).is_err());
        let mut changed_exe=id.clone();
        changed_exe.executable=format!("{:x}",Sha256::digest(b"altered Windows executable"));
        assert!(manifest_with_keys(&env,&changed_exe,"windows","x86_64",&[("beta",&pubkey)]).is_err());
        let mut changed=id.clone();
        changed.companions.insert("sdl3.dll".into(),format!("{:x}",Sha256::digest(b"altered dll")));
        assert!(manifest_with_keys(&env,&changed,"windows","x86_64",&[("beta",&pubkey)]).is_err());
        changed.companions.clear();
        assert!(manifest_with_keys(&env,&changed,"windows","x86_64",&[("beta",&pubkey)]).is_err());
        let mut newer=m.clone();newer.capabilities.rcsp=2;
        let env=sign(&s.0,&privkey,&newer)?;
        assert!(manifest_with_keys(&env,&id,"windows","x86_64",&[("beta",&pubkey)]).is_err());
        let old=manifest(&id,4669,"windows");
        assert!(manifest_with_keys(&sign(&s.0,&privkey,&old)?,&id,"windows","x86_64",&[("beta",&pubkey)]).is_err());
        Ok(())
    }

    #[test]
    fn verified_public_historical_linux_artifacts_if_available()->Result<()>{
        let Some(source)=std::env::var_os("WAYGATE_HISTORICAL_FIXTURE") else{return Ok(());};
        let source=PathBuf::from(source);
        let s=Scratch::new()?;
        for (edition,absolute) in [("nightly",4754),("light",4757)] {
            let folder=s.0.join(edition);fs::create_dir(&folder)?;
            let exe=folder.join(format!("ReCaver-{edition}"));
            let zip=source.join(format!("{edition}.zip"));
            let mut archive=zip::ZipArchive::new(File::open(&zip)?)?;
            std::io::copy(&mut archive.by_name(exe.file_name().unwrap().to_str().unwrap())?, &mut File::create(&exe)?)?;
            fs::set_permissions(&exe,fs::Permissions::from_mode(0o700))?;
            fs::copy(source.join(format!("{edition}.catalog")),sidecar(&exe,CATALOG_SUFFIX))?;
            fs::copy(&zip,sidecar(&exe,PACKAGE_SUFFIX))?;
            let identity=crate::engines::identity(&exe)?;
            let proof=official(&exe,&identity)?.expect("actual Aevora pin");
            assert_eq!(proof.release_build,35);
            let info=crate::engines::capabilities(&exe)?;
            assert_eq!(info.build,Some(absolute));
            crate::engines::verify_detected(&info,&proof)?;
            let proof_zip=sidecar(&exe,PACKAGE_SUFFIX);
            fs::OpenOptions::new().append(true).open(&proof_zip)?.write_all(b"tamper")?;
            assert!(official(&exe,&identity).is_err());
            fs::copy(&zip,&proof_zip)?;
            fs::OpenOptions::new().append(true).open(&exe)?.write_all(b"tamper")?;
            assert!(official(&exe,&crate::engines::identity(&exe)?).is_err());
            println!("Verified historical stable {edition} release build 35, absolute {absolute}");
        }
        Ok(())
    }
}
