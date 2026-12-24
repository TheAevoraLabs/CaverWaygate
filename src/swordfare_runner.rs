// SPDX-License-Identifier: GPL-3.0-only
//! Release runner binding without changing the older launcher-only update schema.
//! A verified sibling wins; an older or missing sibling is left untouched.
use crate::library::Result;
use std::path::{Path, PathBuf};

#[cfg(waygate_bundled_swordfare)]
const BUNDLED: &[u8] = include_bytes!(env!("WAYGATE_BUNDLED_SWORDF"));

pub(crate) fn bundled_digest() -> Option<String> {
    #[cfg(waygate_bundled_swordfare)]
    {
        use sha2::{Digest, Sha256};
        return Some(format!("{:x}", Sha256::digest(BUNDLED)));
    }
    #[cfg(not(waygate_bundled_swordfare))]
    None
}

pub(crate) fn resolve(directory: &Path) -> Result<Option<PathBuf>> {
    #[cfg(waygate_bundled_swordfare)]
    {
        let dirs = directories::ProjectDirs::from("org", "Aevora", "CaverWaygate")
            .ok_or("No private Swordfare runtime cache")?;
        return linux::resolve(directory, dirs.cache_dir(), BUNDLED).map(Some);
    }
    #[cfg(not(waygate_bundled_swordfare))]
    {
        let _ = directory;
        Ok(None)
    }
}

#[cfg(all(target_os="linux", any(test, waygate_bundled_swordfare)))]
mod linux {
    use super::*;
    use sha2::{Digest, Sha256};
    use std::{fs::{self, File, OpenOptions}, io::{Read, Write}, os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt, PermissionsExt}};

    fn file_matches(path: &Path, digest: &[u8], size: usize, private: bool) -> bool {
        let Ok(mut file) = OpenOptions::new().read(true).custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK).open(path) else { return false; };
        let Ok(meta) = file.metadata() else { return false; };
        if !meta.is_file() || meta.len() != size as u64 || meta.mode() & 0o111 == 0 ||
            (private && (meta.uid()!=unsafe { libc::geteuid() } || meta.mode() & 0o777 != 0o700)) { return false; }
        let mut hash=Sha256::new();
        let mut buf=[0u8;65536];
        let mut total=0usize;
        loop {
            let Ok(n)=file.read(&mut buf) else { return false; };
            if n==0 { break; }
            total+=n;
            if total>size { return false; }
            hash.update(&buf[..n]);
        }
        total==size && hash.finalize().as_slice()==digest
    }

    fn private_dir(dir: &Path) -> Result<()> {
        match fs::DirBuilder::new().mode(0o700).create(dir) {
            Ok(()) => (),
            Err(e) if e.kind()==std::io::ErrorKind::AlreadyExists => (),
            Err(e) => return Err(e.into()),
        }
        let meta=fs::symlink_metadata(dir)?;
        if !meta.is_dir() || meta.uid()!=unsafe { libc::geteuid() } || meta.mode() & 0o777 != 0o700 {
            return Err("Swordfare runtime cache is not a private owned directory".into());
        }
        Ok(())
    }

    struct Temporary(PathBuf);
    impl Drop for Temporary {
        fn drop(&mut self) { let _=fs::remove_file(&self.0); }
    }

    pub(super) fn resolve(directory: &Path, cache: &Path, bytes: &[u8]) -> Result<PathBuf> {
        let digest=Sha256::digest(bytes);
        let sibling=directory.join("swordfare-runner");
        if file_matches(&sibling,digest.as_slice(),bytes.len(),false) {
            return Ok(sibling);
        }
        // Never replace the installed sibling: an older launcher may still be
        // running or the user may need it for rollback. This version owns only
        // its content-addressed cache entry, which can safely be reused.
        fs::create_dir_all(cache)?;
        let private=cache.join("swordfare-runtime-v1");
        private_dir(&private)?;
        let dest=private.join(format!("swordfare-runner-{digest:x}"));
        if file_matches(&dest,digest.as_slice(),bytes.len(),true) { return Ok(dest); }
        let tmp=Temporary(private.join(format!(".pending-{}-{}",std::process::id(),crate::library::stamp())));
        {
            let mut file=OpenOptions::new().write(true).create_new(true).mode(0o700).open(&tmp.0)?;
            file.write_all(bytes)?;
            file.set_permissions(fs::Permissions::from_mode(0o700))?;
            file.sync_all()?;
        }
        if !file_matches(&tmp.0,digest.as_slice(),bytes.len(),true) {
            return Err("Embedded Swordfare runner write did not verify".into());
        }
        // Another launcher with identical content may finish first. Either
        // complete inode is safe; never expose partially written executables.
        fs::rename(&tmp.0,&dest)?;
        File::open(&private)?.sync_all()?;
        if !file_matches(&dest,digest.as_slice(),bytes.len(),true) {
            return Err("Installed Swordfare runner failed integrity verification".into());
        }
        Ok(dest)
    }

    #[cfg(test)]
    mod tests {
        use super::*;
        struct Scratch(PathBuf);
        impl Drop for Scratch { fn drop(&mut self){let _=fs::remove_dir_all(&self.0);} }
        fn scratch() -> Result<Scratch> {
            let path=std::env::temp_dir().join(format!("waygate-runner-{}-{}",std::process::id(),crate::library::stamp()));
            fs::create_dir(&path)?;
            Ok(Scratch(path))
        }

        #[test]
        fn verified_sibling_needs_no_cache() -> Result<()> {
            let d=scratch()?; let cache=d.0.join("cache");
            let sibling=d.0.join("swordfare-runner");
            fs::write(&sibling,b"new runner")?;
            fs::set_permissions(&sibling,fs::Permissions::from_mode(0o755))?;
            assert_eq!(resolve(&d.0,&cache,b"new runner")?,sibling);
            assert!(!cache.exists());
            Ok(())
        }

        #[test]
        fn migration_preserves_old_runner_and_repairs_cache() -> Result<()> {
            let d=scratch()?; let cache=d.0.join("cache");
            let sibling=d.0.join("swordfare-runner");
            fs::write(&sibling,b"old runner")?;
            fs::set_permissions(&sibling,fs::Permissions::from_mode(0o755))?;
            let runner=resolve(&d.0,&cache,b"new runner")?;
            assert_ne!(runner,sibling);
            assert_eq!(fs::read(&sibling)?,b"old runner");
            assert_eq!(fs::read(&runner)?,b"new runner");
            assert_eq!(fs::metadata(&runner)?.mode()&0o777,0o700);
            let inode=fs::metadata(&runner)?.ino();
            assert_eq!(resolve(&d.0,&cache,b"new runner")?,runner);
            assert_eq!(fs::metadata(&runner)?.ino(),inode);
            fs::write(&runner,b"bad runner")?;
            assert_eq!(resolve(&d.0,&cache,b"new runner")?,runner);
            assert_eq!(fs::read(&runner)?,b"new runner");
            assert_eq!(fs::read(&sibling)?,b"old runner");
            Ok(())
        }

        #[test]
        fn symlink_cache_directory_is_rejected() -> Result<()> {
            let d=scratch()?; let cache=d.0.join("cache");
            fs::create_dir(&cache)?;
            std::os::unix::fs::symlink(&d.0,cache.join("swordfare-runtime-v1"))?;
            assert!(resolve(&d.0,&cache,b"new runner").is_err());
            Ok(())
        }

        #[test]
        fn simultaneous_extraction_is_atomic() -> Result<()> {
            let d=scratch()?; let cache=d.0.join("cache");
            let paths=std::thread::scope(|s| {
                let a=s.spawn(|| resolve(&d.0,&cache,b"new runner").unwrap());
                let b=s.spawn(|| resolve(&d.0,&cache,b"new runner").unwrap());
                (a.join().unwrap(),b.join().unwrap())
            });
            assert_eq!(paths.0,paths.1);
            assert_eq!(fs::read(&paths.0)?,b"new runner");
            assert_eq!(fs::read_dir(paths.0.parent().unwrap())?.count(),1);
            Ok(())
        }
    }
}
