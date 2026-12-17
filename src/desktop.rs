// SPDX-License-Identifier: GPL-3.0-only

use crate::library::Result;
use std::{env, path::Path};

pub const ID: &str = "org.aevora.CaverWaygate";
pub const NAME: &str = "Caver Waygate";
pub const ICON: &[u8] = include_bytes!("../assets/waygate-icon.png");

pub fn register() -> Result<&'static str> {
    register_at(&env::current_exe()?)
}

pub fn menu() -> &'static str {
    if cfg!(target_os = "windows") {
        "Start menu"
    } else if cfg!(target_os = "macos") {
        "Applications"
    } else {
        "app menu"
    }
}

#[cfg(all(unix, not(target_os = "macos")))]
fn register_at(exe: &Path) -> Result<&'static str> {
    use directories::BaseDirs;
    let dirs = BaseDirs::new().ok_or("Cannot locate the per-user app menu")?;
    let data = dirs.data_dir();
    let path = install_freedesktop(exe, data)?;
    // GNOME and KDE pick up changes to ~/.local/share/applications directly.
    if !path.is_file() {
        return Err("The desktop entry was not created".into());
    }
    Ok("Caver Waygate was added to the app menu.")
}

#[cfg(all(unix, not(target_os = "macos")))]
fn install_freedesktop(exe: &Path, data: &Path) -> Result<std::path::PathBuf> {
    use std::fs;
    // GLib checks the first executable before expanding field codes (including %%).
    // Keep that executable constant; pass the real path as data, never shell source.
    let path_arg = desktop_exec(exe)?;
    let exec = format!("/bin/sh -c {} waygate {path_arg}", quote_arg("exec \"$1\""));
    let apps = data.join("applications");
    let icons = data.join("icons/hicolor/256x256/apps");
    let entry = apps.join(format!("{ID}.desktop"));
    let icon = icons.join(format!("{ID}.png"));
    let marker = "X-CaverWaygate-Managed=true";
    if let Ok(current) = fs::read_to_string(&entry) {
        if !current.lines().any(|line| line == marker) {
            return Err("An unmanaged Caver Waygate app entry already exists.".into());
        }
    }
    // The icon path is explicit, so the menu need not wait for a theme cache refresh.
    let icon_path = icon
        .to_str()
        .ok_or("The icon folder must use a UTF-8 path")?;
    if icon_path.chars().any(char::is_control) {
        return Err("The icon folder contains unsupported characters.".into());
    }
    let icon_path = icon_path.replace('\\', "\\\\");
    let contents = format!(
        "[Desktop Entry]\nType=Application\nVersion=1.0\nName={NAME}\nComment=Launch ReCaver and manage Swordigo profiles\nExec={exec}\nIcon={icon_path}\nTerminal=false\nStartupWMClass={ID}\nCategories=Game;\n{marker}\n"
    );
    fs::create_dir_all(&apps)?;
    fs::create_dir_all(&icons)?;
    // Publish the entry last; the menu never sees a new entry with a missing icon.
    atomic_write(&icon, ICON)?;
    atomic_write(&entry, contents.as_bytes())?;
    Ok(entry)
}

#[cfg(all(unix, not(target_os = "macos")))]
fn atomic_write(path: &Path, bytes: &[u8]) -> Result<()> {
    use std::{
        fs,
        io::Write,
        time::{SystemTime, UNIX_EPOCH},
    };
    let nonce = SystemTime::now().duration_since(UNIX_EPOCH)?.as_nanos();
    let tmp = path.with_extension(format!("{}.{}.tmp", std::process::id(), nonce));
    let mut file = fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&tmp)?;
    let result = file.write_all(bytes).and_then(|()| {
        drop(file);
        fs::rename(&tmp, path)
    });
    if result.is_err() {
        let _ = fs::remove_file(tmp);
    }
    Ok(result?)
}

#[cfg(all(unix, not(target_os = "macos")))]
fn desktop_exec(exe: &Path) -> Result<String> {
    let path = exe.to_str().ok_or("The launcher must use a UTF-8 path")?;
    if !exe.is_absolute() || path.chars().any(char::is_control) {
        return Err("The launcher path is not suitable for an app menu shortcut.".into());
    }
    Ok(quote_arg(path))
}

#[cfg(all(unix, not(target_os = "macos")))]
fn quote_arg(arg: &str) -> String {
    // Exec has an argument-quoting layer on top of .desktop string escaping.
    let mut escaped = String::from("\"");
    for ch in arg.chars() {
        match ch {
            '\\' => escaped.push_str("\\\\\\\\"),
            '"' | '`' | '$' => {
                escaped.push_str("\\\\");
                escaped.push(ch);
            }
            '%' => escaped.push_str("%%"),
            _ => escaped.push(ch),
        }
    }
    escaped.push('"');
    escaped
}

#[cfg(windows)]
fn register_at(exe: &Path) -> Result<&'static str> {
    use std::{
        os::windows::process::CommandExt,
        path::PathBuf,
        process::{Command, Stdio},
    };
    let root = env::var_os("SystemRoot").ok_or("Cannot locate Windows PowerShell")?;
    let powershell = PathBuf::from(root).join("System32/WindowsPowerShell/v1.0/powershell.exe");
    let script = r#"
$ErrorActionPreference = 'Stop'
$programs = [Environment]::GetFolderPath('Programs')
if (-not $programs) { throw 'Cannot find the per-user Start menu' }
[void][IO.Directory]::CreateDirectory($programs)
$link = [IO.Path]::Combine($programs, 'Caver Waygate.lnk')
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($link)
$description = 'Caver Waygate | Aevora Labs'
if ([IO.File]::Exists($link) -and $shortcut.Description -ne $description) { exit 22 }
$exe = $env:CAVER_WAYGATE_SHORTCUT_EXE
if (-not [IO.File]::Exists($exe)) { exit 23 }
$shortcut.TargetPath = $exe
$shortcut.WorkingDirectory = [IO.Path]::GetDirectoryName($exe)
$shortcut.IconLocation = $exe + ',0'
$shortcut.Description = $description
$shortcut.Save()
if (-not [IO.File]::Exists($link)) { exit 24 }
"#;
    let status = Command::new(powershell)
        .args([
            "-NoLogo",
            "-NoProfile",
            "-NonInteractive",
            "-Command",
            script,
        ])
        .env("CAVER_WAYGATE_SHORTCUT_EXE", exe)
        .creation_flags(0x0800_0000) // CREATE_NO_WINDOW
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()?;
    match status.code() {
        Some(0) => Ok("Caver Waygate was added to the Start menu."),
        Some(22) => Err("An unmanaged Caver Waygate shortcut already exists.".into()),
        _ => Err("Windows could not create the Start menu shortcut.".into()),
    }
}

#[cfg(target_os = "macos")]
fn register_at(exe: &Path) -> Result<&'static str> {
    use std::{fs, os::unix::fs::symlink};
    let bundle = exe
        .ancestors()
        .find(|p| {
            p.extension().is_some_and(|e| e == "app")
                && exe
                    .parent()
                    .is_some_and(|parent| parent == p.join("Contents/MacOS"))
                && p.join("Contents/Info.plist").is_file()
        })
        .ok_or("This action requires the packaged Caver Waygate.app on macOS.")?;
    let dirs = directories::BaseDirs::new().ok_or("Cannot locate your Applications folder")?;
    let apps = dirs.home_dir().join("Applications");
    if bundle.parent() == Some(apps.as_path())
        || bundle.parent() == Some(Path::new("/Applications"))
    {
        return Ok("Caver Waygate is already in Applications.");
    }
    fs::create_dir_all(&apps)?;
    let link = apps.join("Caver Waygate.app");
    match fs::read_link(&link) {
        Ok(current) if current == bundle => Ok("Caver Waygate is already in Applications."),
        _ => {
            // Do not overwrite an existing app or user-created shortcut.
            symlink(bundle, &link)?;
            Ok("Caver Waygate was added to your Applications folder.")
        }
    }
}

#[cfg(not(any(unix, windows)))]
fn register_at(_: &Path) -> Result<&'static str> {
    Err("This platform does not support app menu shortcuts in Waygate.".into())
}

#[cfg(all(test, unix, not(target_os = "macos")))]
mod tests {
    use super::*;

    #[test]
    fn quotes_paths_without_shell_expansion() {
        assert_eq!(
            desktop_exec(Path::new("/games/Waygate Launcher/waygate")).unwrap(),
            "\"/games/Waygate Launcher/waygate\""
        );
        assert_eq!(
            desktop_exec(Path::new("/games/100%/waygate")).unwrap(),
            "\"/games/100%%/waygate\""
        );
        assert!(desktop_exec(Path::new("/games/bad\npath")).is_err());
    }

    #[test]
    fn installs_and_updates_only_its_own_entry() -> Result<()> {
        let data = env::temp_dir().join(format!("waygate-desktop-test-{}", std::process::id()));
        std::fs::create_dir(&data)?;
        let result = (|| -> Result<()> {
            let entry = install_freedesktop(Path::new("/games/Waygate Launcher/waygate"), &data)?;
            let text = std::fs::read_to_string(&entry)?;
            assert!(text.contains(&format!("StartupWMClass={ID}")));
            assert_eq!(
                std::fs::read(data.join(format!("icons/hicolor/256x256/apps/{ID}.png")))?,
                ICON
            );
            install_freedesktop(Path::new("/moved/waygate"), &data)?;
            assert!(std::fs::read_to_string(&entry)?.contains("/moved/waygate"));
            std::fs::write(&entry, "[Desktop Entry]\nName=User entry\n")?;
            assert!(install_freedesktop(Path::new("/other/waygate"), &data).is_err());
            assert!(std::fs::read_to_string(&entry)?.contains("User entry"));
            Ok(())
        })();
        std::fs::remove_dir_all(data)?;
        result
    }
}
