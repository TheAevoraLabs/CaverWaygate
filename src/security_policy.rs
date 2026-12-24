// SPDX-License-Identifier: GPL-3.0-only
//! The launcher requests policy; it never authorizes it. A credential is opaque
//! signed bearer material, validated only by the negotiated native engine.
use crate::library::{Result, stamp};
use serde::{Deserialize, Serialize};
use std::{fs::{self, File, OpenOptions}, io::Write, path::{Path, PathBuf}, process::Command};

pub(crate) const CREDENTIAL_NAME: &str = "aegis-authorization";
pub(crate) const CREDENTIAL_LIMIT: usize = 16384;
const MODERN_HUD: u64 = 1 << 0;
const ORIGINAL_HUD: u64 = 1 << 1;
const RENDERING_STATISTICS: u64 = 1 << 2;
const COLLISION: u64 = 1 << 3;
const WORLD_ONLY: u64 = 1 << 4;
const HUD_MASK: u64 = MODERN_HUD | ORIGINAL_HUD | RENDERING_STATISTICS;
const ALL_CAPABILITIES_V1: u64 = (1 << 18) - 1;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum RequestedProfile {
    Explicit,
    Developer,
    #[default]
    #[serde(other)]
    Protected,
}
impl RequestedProfile {
    pub(crate) fn token(self) -> &'static str {
        match self { Self::Protected => "protected", Self::Explicit => "explicit", Self::Developer => "developer" }
    }
    pub(crate) fn label(self) -> &'static str {
        match self { Self::Protected => "Protected", Self::Explicit => "Diagnostics", Self::Developer => "Developer" }
    }
    fn parse(v: &str) -> Option<Self> {
        match v {
            "protected" => Some(Self::Protected),
            "explicit" => Some(Self::Explicit),
            "developer" => Some(Self::Developer),
            _ => None,
        }
    }
}
#[derive(Clone, Copy, Debug, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub(crate) struct SecurityOptions {
    pub(crate) profile: RequestedProfile,
    pub(crate) hud: bool,
    pub(crate) collision: bool,
    pub(crate) world_only: bool,
    pub(crate) terminal_listen: bool,
}
impl Default for SecurityOptions {
    fn default() -> Self {
        Self { profile: RequestedProfile::Protected, hud: true, collision: false, world_only: false, terminal_listen: false }
    }
}
impl SecurityOptions {
    pub(crate) fn diagnostic_mask(self) -> u64 {
        if self.profile != RequestedProfile::Explicit { return 0; }
        (if self.hud { HUD_MASK } else { 0 }) |
        (if self.collision { COLLISION } else { 0 }) |
        (if self.world_only { WORLD_ONLY } else { 0 })
    }
    pub(crate) fn select(&mut self, profile: RequestedProfile) {
        self.profile = profile;
        // Require a new deliberate network opt-in when leaving Developer.
        if profile != RequestedProfile::Developer { self.terminal_listen = false; }
    }
    pub(crate) fn requests_render_stats(self) -> bool {
        self.profile == RequestedProfile::Developer || self.diagnostic_mask() & RENDERING_STATISTICS != 0
    }
    pub(crate) fn apply(self, cmd: &mut Command, aegis_v1: bool, smoke: bool) {
        // No credential, key or authority token crosses argv/env. The engine
        // reads its own instance data directory and rejects invalid credentials.
        let requested = if smoke { Self::default() } else { self };
        if aegis_v1 {
            cmd.args(["--aegis-policy", requested.profile.token(), "--aegis-diagnostics"])
                .arg(requested.diagnostic_mask().to_string());
            if requested.profile == RequestedProfile::Developer && requested.terminal_listen {
                cmd.arg("--aegis-terminal-listen");
            }
        }
        // A legacy engine's old switch is best effort only; it is not AEGIS.
        // Never forward an unsupported request for developer tools.
        if !aegis_v1 || requested.profile != RequestedProfile::Developer {
            cmd.arg("--no-console");
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum CredentialState {
    Missing,
    Present,
    Unsafe,
}
impl CredentialState {
    pub(crate) fn label(self) -> &'static str {
        match self {
            Self::Missing => "No credential stored",
            Self::Present => "Credential saved; native validation pending",
            Self::Unsafe => "Invalid or unsafe credential file; replace or remove",
        }
    }
}
fn safe_directory(path: &Path) -> Result<()> {
    let meta = fs::symlink_metadata(path)?;
    if !meta.is_dir() || is_link(&meta) { return Err("Unsafe authorization directory".into()); }
    Ok(())
}
fn is_link(meta: &fs::Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        // Includes directory junctions and other reparse points.
        meta.file_attributes() & 0x400 != 0
    }
    #[cfg(not(windows))]
    { meta.file_type().is_symlink() }
}
fn authorization_path(profile: &Path) -> Result<PathBuf> {
    safe_directory(profile)?;
    let data = profile.join("data");
    safe_directory(&data)?;
    Ok(data.join(CREDENTIAL_NAME))
}
fn inspect(path: &Path) -> std::io::Result<CredentialState> {
    let meta = match fs::symlink_metadata(path) {
        Ok(meta) => meta,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(CredentialState::Missing),
        Err(e) => return Err(e),
    };
    if !meta.is_file() || is_link(&meta) || meta.len() == 0 || meta.len() > CREDENTIAL_LIMIT as u64 {
        return Ok(CredentialState::Unsafe);
    }
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        if meta.mode() & 0o077 != 0 || meta.uid() != unsafe { libc::geteuid() } || meta.nlink() != 1 {
            return Ok(CredentialState::Unsafe);
        }
    }
    Ok(CredentialState::Present)
}
pub(crate) fn credential_state(profile: &Path) -> CredentialState {
    authorization_path(profile).ok().and_then(|p| inspect(&p).ok()).unwrap_or(CredentialState::Unsafe)
}
fn validate_text(text: &str) -> Result<()> {
    if text.is_empty() || text.len() > CREDENTIAL_LIMIT || text.trim().is_empty()
        || text.chars().any(|c| c.is_control() && !matches!(c, '\r' | '\n' | '\t')) {
        return Err("Credential text is empty, oversized, or malformed".into());
    }
    Ok(())
}
fn private_file(path: &Path) -> std::io::Result<File> {
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        OpenOptions::new().write(true).create_new(true).mode(0o600)
            .custom_flags(libc::O_NOFOLLOW).open(path)
    }
    #[cfg(windows)]
    { windows_private_file(path) }
    #[cfg(not(any(unix, windows)))]
    { let _ = path; Err(std::io::Error::new(std::io::ErrorKind::Unsupported, "Private credential storage unavailable")) }
}
#[cfg(windows)]
fn windows_private_file(path: &Path) -> std::io::Result<File> {
    // Set a protected DACL before the first credential byte is written. OWNER
    // RIGHTS and SYSTEM have full access; no inherited broad directory ACL.
    use std::{ffi::c_void, os::windows::{ffi::OsStrExt, io::FromRawHandle}, ptr};
    #[repr(C)]
    struct SecurityAttributes { length: u32, descriptor: *mut c_void, inherit_handle: i32 }
    #[link(name = "advapi32")]
    unsafe extern "system" {
        fn ConvertStringSecurityDescriptorToSecurityDescriptorW(s: *const u16, revision: u32, descriptor: *mut *mut c_void, size: *mut u32) -> i32;
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn CreateFileW(name: *const u16, access: u32, share: u32, security: *mut SecurityAttributes, create: u32, flags: u32, template: *mut c_void) -> *mut c_void;
        fn LocalFree(handle: *mut c_void) -> *mut c_void;
    }
    let sddl: Vec<u16> = "D:P(A;;FA;;;OW)(A;;FA;;;SY)".encode_utf16().chain([0]).collect();
    let filename: Vec<u16> = path.as_os_str().encode_wide().chain([0]).collect();
    let mut descriptor = ptr::null_mut();
    unsafe {
        if ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.as_ptr(), 1, &mut descriptor, ptr::null_mut()) == 0 {
            return Err(std::io::Error::last_os_error());
        }
        let mut attributes = SecurityAttributes { length: std::mem::size_of::<SecurityAttributes>() as u32, descriptor, inherit_handle: 0 };
        let handle = CreateFileW(filename.as_ptr(), 0x40000000 /*GENERIC_WRITE*/, 0,
            &mut attributes, 1 /*CREATE_NEW*/, 0x80 /*FILE_ATTRIBUTE_NORMAL*/, ptr::null_mut());
        let error = if handle == (-1isize as *mut c_void) { Some(std::io::Error::last_os_error()) } else { None };
        LocalFree(descriptor);
        match error { Some(error) => Err(error), None => Ok(File::from_raw_handle(handle)) }
    }
}
pub(crate) fn store_credential(profile: &Path, text: &str) -> Result<()> {
    validate_text(text)?;
    let path = authorization_path(profile)?;
    if let Ok(meta) = fs::symlink_metadata(&path) {
        if !meta.is_file() || is_link(&meta) { return Err("Refusing to replace unsafe authorization path; remove it first".into()); }
    }
    let tmp = path.with_file_name(format!(".aegis-credential-{}", stamp()));
    let mut output = private_file(&tmp)?;
    let result = (|| -> std::io::Result<()> {
        output.write_all(text.as_bytes())?;
        output.sync_all()?;
        drop(output);
        fs::rename(&tmp, &path)?;
        #[cfg(unix)]
        File::open(path.parent().expect("credential parent"))?.sync_all()?;
        Ok(())
    })();
    if result.is_err() { let _ = fs::remove_file(tmp); }
    result?;
    Ok(())
}
pub(crate) fn remove_credential(profile: &Path) -> Result<()> {
    let p = authorization_path(profile)?;
    // A symlink is removed as a directory entry, never followed.
    match fs::remove_file(&p) {
        Ok(()) => {
            #[cfg(unix)]
            File::open(p.parent().expect("credential parent"))?.sync_all()?;
            Ok(())
        }
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(err) => Err(err.into()),
    }
}

/// Only capability negotiation permits accepting a native policy event. The
/// event is descriptive of the engine process, never proof of client integrity.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum SessionPolicy {
    Awaiting,
    Unsupported,
    Unconfirmed,
    Confirmed { authorized: RequestedProfile, effective: RequestedProfile, mask: u64 },
}
impl SessionPolicy {
    pub(crate) fn parse(line: &str) -> Option<Self> {
        if line.len() > 512 { return None; }
        #[derive(Deserialize)]
        struct Wire { authorized: String, effective: String, capabilities: u64 }
        let w: Wire = serde_json::from_str(line).ok()?;
        let authorized = RequestedProfile::parse(&w.authorized)?;
        let effective = RequestedProfile::parse(&w.effective)?;
        let allowed = |p| match p {
            RequestedProfile::Protected => 0,
            RequestedProfile::Explicit => ALL_CAPABILITIES_V1 & ((1 << 5) - 1),
            RequestedProfile::Developer => ALL_CAPABILITIES_V1,
        };
        if allowed(effective) & !allowed(authorized) != 0 || w.capabilities & !allowed(effective) != 0 { return None; }
        Some(Self::Confirmed{authorized, effective, mask: w.capabilities})
    }
    pub(crate) fn accepts(self, next: Self, requested: RequestedProfile) -> bool {
        let rank = |p| match p { RequestedProfile::Protected => 0, RequestedProfile::Explicit => 1, RequestedProfile::Developer => 2 };
        let Self::Confirmed{authorized,effective,mask}=next else { return false; };
        if rank(authorized)>rank(requested) { return false; }
        match self {
            Self::Awaiting => true,
            Self::Confirmed{authorized: old_auth,effective: old_eff,mask: old_mask} =>
                old_auth==authorized && rank(effective)<=rank(old_eff) && mask & !old_mask == 0,
            _ => false,
        }
    }
    pub(crate) fn label(self) -> String {
        match self {
            Self::Awaiting => "AEGIS: waiting for the native policy report".into(),
            Self::Unsupported => "AEGIS unavailable in this engine; fair-play not verified".into(),
            Self::Unconfirmed => "AEGIS native policy not confirmed".into(),
            Self::Confirmed{authorized,effective,..} => format!("AEGIS: {} effective ({} authorized)", effective.label(), authorized.label()),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn native_status_is_bounded_and_cannot_claim_impossible_v1_matrix() {
        assert!(SessionPolicy::parse(r#"{"authorized":"developer","effective":"explicit","capabilities":7}"#).is_some());
        assert!(SessionPolicy::parse(r#"{"authorized":"protected","effective":"developer","capabilities":0}"#).is_none());
        assert!(SessionPolicy::parse(r#"{"authorized":"protected","effective":"protected","capabilities":1}"#).is_none());
        assert!(SessionPolicy::parse(r#"{"authorized":"explicit","effective":"explicit","capabilities":32}"#).is_none());
        assert!(SessionPolicy::parse(r#"{"authorized":"unknown","effective":"protected","capabilities":0}"#).is_none());
        assert!(SessionPolicy::parse(&"x".repeat(513)).is_none());
        let dev=SessionPolicy::parse(r#"{"authorized":"developer","effective":"developer","capabilities":262143}"#).unwrap();
        let diagnostics=SessionPolicy::parse(r#"{"authorized":"developer","effective":"explicit","capabilities":7}"#).unwrap();
        assert!(!SessionPolicy::Awaiting.accepts(dev,RequestedProfile::Protected));
        assert!(SessionPolicy::Awaiting.accepts(dev,RequestedProfile::Developer));
        assert!(dev.accepts(diagnostics,RequestedProfile::Developer));
        assert!(!diagnostics.accepts(dev,RequestedProfile::Developer));
        assert!(!SessionPolicy::Unsupported.accepts(dev,RequestedProfile::Developer));
    }
    #[test]
    fn credential_is_opaque_bounded_private_and_removable() -> Result<()> {
        let root = std::env::temp_dir().join(format!("waygate-aegis-{}",stamp()));
        struct Cleanup(PathBuf);
        impl Drop for Cleanup { fn drop(&mut self) { let _=fs::remove_dir_all(&self.0); } }
        let _cleanup=Cleanup(root.clone());
        fs::create_dir_all(root.join("data"))?;
        assert_eq!(credential_state(&root),CredentialState::Missing);
        assert!(store_credential(&root,"").is_err());
        assert!(store_credential(&root,"\0invalid").is_err());
        assert!(store_credential(&root,&"x".repeat(CREDENTIAL_LIMIT+1)).is_err());
        store_credential(&root,"fixture-opaque\nnot-an-actual-credential\n")?;
        assert_eq!(credential_state(&root),CredentialState::Present);
        assert_eq!(fs::read(root.join("data").join(CREDENTIAL_NAME))?,b"fixture-opaque\nnot-an-actual-credential\n");
        store_credential(&root,"replacement")?;
        assert_eq!(fs::read(root.join("data").join(CREDENTIAL_NAME))?,b"replacement");
        remove_credential(&root)?;
        assert_eq!(credential_state(&root),CredentialState::Missing);
        remove_credential(&root)?;
        Ok(())
    }
    #[cfg(unix)]
    #[test]
    fn credential_rejects_link_redirection_and_permissive_modes() -> Result<()> {
        use std::os::unix::fs::{PermissionsExt, symlink};
        let root = std::env::temp_dir().join(format!("waygate-aegis-link-{}",stamp()));
        struct Cleanup(PathBuf);
        impl Drop for Cleanup { fn drop(&mut self) { let _=fs::remove_dir_all(&self.0); } }
        let _cleanup=Cleanup(root.clone());
        fs::create_dir_all(root.join("data"))?;
        let p=root.join("data").join(CREDENTIAL_NAME);
        let sentinel=root.join("sentinel");
        fs::write(&sentinel,b"intact")?;
        symlink(&sentinel,&p)?;
        assert_eq!(credential_state(&root),CredentialState::Unsafe);
        assert!(store_credential(&root,"replacement").is_err());
        remove_credential(&root)?;
        assert_eq!(fs::read(&sentinel)?, b"intact");
        store_credential(&root,"fixture")?;
        fs::set_permissions(&p,fs::Permissions::from_mode(0o644))?;
        assert_eq!(credential_state(&root),CredentialState::Unsafe);
        remove_credential(&root)?;
        fs::remove_dir(root.join("data"))?;
        symlink(&root,root.join("data"))?;
        assert!(store_credential(&root,"redirect").is_err());
        assert!(!root.join(CREDENTIAL_NAME).exists());
        Ok(())
    }
}
