// SPDX-FileCopyrightText: 2026 Quantum Creeper / Aevora Labs
// SPDX-License-Identifier: GPL-3.0-only

//! Diagnostic formatting, personal-path redaction, and safe export utilities.
//!
//! These helpers format structured launch/health results supplied by the backend
//! without owning recovery policy, probe execution, or diagnostic transport.

use serde::{Deserialize, Serialize};
use std::fs;
use std::io::Write;
use std::path::Path;

/// Outcome severity for an individual diagnostic check or report.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CheckStatus {
    Passed,
    Warning,
    Failed,
    Skipped,
}

impl CheckStatus {
    pub fn badge(self) -> &'static str {
        match self {
            Self::Passed => "PASS",
            Self::Warning => "WARN",
            Self::Failed => "FAIL",
            Self::Skipped => "SKIP",
        }
    }
}

/// Structured result of a single backend-supplied preflight or launch check.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct DiagnosticCheck {
    pub id: String,
    pub title: String,
    pub status: CheckStatus,
    pub summary: String,
    #[serde(default)]
    pub technical_detail: Option<String>,
}

/// Declarative recovery action descriptor supplied to the Launch Recovery Manager.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct RecoveryActionDescriptor {
    pub id: String,
    pub label: String,
    pub description: String,
    /// True if this is the primary recommended action for the current failure.
    #[serde(default)]
    pub primary: bool,
    /// True if the action modifies files/settings and should be labelled clearly.
    #[serde(default)]
    pub destructive: bool,
}

/// Structured diagnostic report consumed by the Launch Recovery Manager UI.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct DiagnosticReport {
    pub title: String,
    pub explanation: String,
    pub timestamp: String,
    pub waygate_version: String,
    pub profile_name: String,
    pub runtime_label: String,
    #[serde(default)]
    pub checks: Vec<DiagnosticCheck>,
    #[serde(default)]
    pub actions: Vec<RecoveryActionDescriptor>,
    #[serde(default)]
    pub technical_log: String,
}

impl DiagnosticReport {
    pub fn passed_count(&self) -> usize {
        self.checks
            .iter()
            .filter(|c| c.status == CheckStatus::Passed)
            .count()
    }

    pub fn failed_count(&self) -> usize {
        self.checks
            .iter()
            .filter(|c| c.status == CheckStatus::Failed)
            .count()
    }

    pub fn warning_count(&self) -> usize {
        self.checks
            .iter()
            .filter(|c| c.status == CheckStatus::Warning)
            .count()
    }
}

/// Redact personal filesystem paths, explicit structured roots, and obvious secret tokens.
pub fn redact_text_with_roots(input: &str, roots: &[(&Path, &str)]) -> String {
    let mut out = input.to_owned();

    // Replace explicit caller-supplied roots first (longest first to avoid partial prefix shadowing).
    // Match raw, forward-slash, backslash, and escaped-JSON variants (case-insensitive for Windows drive paths).
    let mut sorted: Vec<(String, &str)> = roots
        .iter()
        .filter(|(p, _)| !p.as_os_str().is_empty())
        .map(|(p, label)| (p.display().to_string(), *label))
        .collect();
    sorted.sort_by(|a, b| b.0.len().cmp(&a.0.len()));
    for (raw, label) in sorted {
        if raw.len() < 3 {
            continue;
        }
        let fwd = raw.replace('\\', "/");
        let back = raw.replace('/', "\\");
        let back_json = back.replace('\\', "\\\\");
        let fwd_json = fwd.replace('/', "\\/");
        let is_win = raw.as_bytes().get(1) == Some(&b':') || fwd.starts_with("//");
        for variant in [raw.as_str(), fwd.as_str(), back.as_str(), back_json.as_str(), fwd_json.as_str()] {
            out = if is_win {
                replace_ascii_case_insensitive(&out, variant, label)
            } else {
                out.replace(variant, label)
            };
        }
    }

    // Replace explicit environment home directories when available.
    for (var, replacement) in [("HOME", "~"), ("USERPROFILE", "%USERPROFILE%")] {
        if let Ok(val) = std::env::var(var)
            && val.len() >= 3
        {
            let fwd = val.replace('\\', "/");
            let back = val.replace('/', "\\");
            let back_json = back.replace('\\', "\\\\");
            let fwd_json = fwd.replace('/', "\\/");
            let is_win = val.as_bytes().get(1) == Some(&b':');
            for variant in [val.as_str(), fwd.as_str(), back.as_str(), back_json.as_str(), fwd_json.as_str()] {
                out = if is_win {
                    replace_ascii_case_insensitive(&out, variant, replacement)
                } else {
                    out.replace(variant, replacement)
                };
            }
        }
    }

    // Redact generic /home/<user>, /Users/<user>, /run/user/<uid>, and mounted volumes
    // (including escaped JSON `\/` separators).
    out = redact_two_prefix_segments(&out, "/run/media/", "<user>", "<volume>", '/');
    out = redact_two_prefix_segments(&out, "/media/", "<user>", "<volume>", '/');
    out = redact_prefix_segment(&out, "/mnt/", "<volume>", '/');
    out = redact_prefix_segment(&out, "/Volumes/", "<volume>", '/');
    out = redact_prefix_segment(&out, "/home/", "<user>", '/');
    out = redact_prefix_segment(&out, "/Users/", "<user>", '/');
    out = redact_prefix_segment(&out, "/run/user/", "<uid>", '/');
    out = redact_prefix_segment(&out, "\\/home\\/", "<user>", '/');
    out = redact_prefix_segment(&out, "\\/Users\\/", "<user>", '/');
    out = redact_prefix_segment(&out, "\\/run\\/user\\/", "<uid>", '/');
    out = redact_prefix_segment(&out, "\\/mnt\\/", "<volume>", '/');
    out = redact_prefix_segment(&out, "\\/Volumes\\/", "<volume>", '/');

    // Redact Windows C:\Users\<user>, C:/Users/<user>, and JSON-escaped C:\\Users\\<user>
    // (case-insensitive drive/Users prefix, bare or trailing, incl. spaces).
    out = redact_windows_users(&out);

    // Redact Windows UNC paths \\server\share\... and escaped JSON \\\\server\\share\\...
    out = redact_unc_paths(&out);

    // Redact simple bearer / token / secret / password patterns in plain logs and JSON.
    for marker in [
        "Authorization: Bearer ",
        "authorization: bearer ",
        "Bearer ",
        "token=",
        "access_token=",
        "api_key=",
        "apikey=",
        "secret=",
        "password=",
    ] {
        out = redact_key_value_token(&out, marker);
    }
    for json_key in ["token", "access_token", "api_key", "secret", "password", "authorization"] {
        out = redact_json_secret(&out, json_key);
    }
    out
}

/// Apply [`redact_text_with_roots`] consistently across every text field of a [`DiagnosticReport`].
pub fn redact_report_with_roots(
    report: &DiagnosticReport,
    roots: &[(&Path, &str)],
) -> DiagnosticReport {
    let clean = |s: &str| redact_text_with_roots(s, roots);
    DiagnosticReport {
        title: clean(&report.title),
        explanation: clean(&report.explanation),
        timestamp: clean(&report.timestamp),
        waygate_version: clean(&report.waygate_version),
        profile_name: clean(&report.profile_name),
        runtime_label: clean(&report.runtime_label),
        checks: report
            .checks
            .iter()
            .map(|c| DiagnosticCheck {
                id: clean(&c.id),
                title: clean(&c.title),
                status: c.status,
                summary: clean(&c.summary),
                technical_detail: c.technical_detail.as_deref().map(clean),
            })
            .collect(),
        actions: report
            .actions
            .iter()
            .map(|a| RecoveryActionDescriptor {
                id: clean(&a.id),
                label: clean(&a.label),
                description: clean(&a.description),
                primary: a.primary,
                destructive: a.destructive,
            })
            .collect(),
        technical_log: clean(&report.technical_log),
    }
}

fn replace_ascii_case_insensitive(input: &str, needle: &str, replacement: &str) -> String {
    if needle.is_empty() {
        return input.to_owned();
    }
    let needle_lower = needle.to_ascii_lowercase();
    let input_lower = input.to_ascii_lowercase();
    if input_lower.len() != input.len() {
        return input.replace(needle, replacement);
    }
    let mut out = String::with_capacity(input.len());
    let mut pos = 0;
    while let Some(rel) = input_lower[pos..].find(&needle_lower) {
        let start = pos + rel;
        let end = start + needle.len();
        if !input.is_char_boundary(start) || !input.is_char_boundary(end) {
            break;
        }
        out.push_str(&input[pos..start]);
        out.push_str(replacement);
        pos = end;
    }
    out.push_str(&input[pos..]);
    out
}

fn redact_json_secret(input: &str, key: &str) -> String {
    let needle = format!("\"{key}\"");
    let lower = input.to_ascii_lowercase();
    if lower.len() != input.len() {
        return input.to_owned();
    }
    let mut out = String::with_capacity(input.len());
    let mut pos = 0;
    while let Some(rel) = lower[pos..].find(&needle) {
        let key_start = pos + rel;
        let after_key = key_start + needle.len();
        if !input.is_char_boundary(key_start) || !input.is_char_boundary(after_key) {
            break;
        }
        let rest = &input[after_key..];
        let ws_len = rest.len() - rest.trim_start().len();
        let after_ws = &rest[ws_len..];
        if let Some(after_colon) = after_ws.strip_prefix(':') {
            let ws2 = after_colon.len() - after_colon.trim_start().len();
            let after_ws2 = &after_colon[ws2..];
            if let Some(after_quote) = after_ws2.strip_prefix('"') {
                // Find closing unescaped quote.
                let mut end = 0;
                let bytes = after_quote.as_bytes();
                let mut escaped = false;
                while end < bytes.len() {
                    let b = bytes[end];
                    if escaped {
                        escaped = false;
                    } else if b == b'\\' {
                        escaped = true;
                    } else if b == b'"' {
                        break;
                    }
                    end += 1;
                }
                if end < bytes.len() {
                    let val_start = after_key + ws_len + 1 + ws2 + 1;
                    out.push_str(&input[pos..val_start]);
                    out.push_str("[REDACTED]");
                    pos = val_start + end;
                    continue;
                }
            }
        }
        out.push_str(&input[pos..after_key]);
        pos = after_key;
    }
    out.push_str(&input[pos..]);
    out
}

/// Redact personal filesystem paths and obvious secret tokens from diagnostic text.
pub fn redact_text(input: &str) -> String {
    redact_text_with_roots(input, &[])
}

fn redact_unc_paths(input: &str) -> String {
    fn without_share(path:&str)->&str {
        let stop = path.find(['\\','/','\n','\r','\t','"','\'',',',')',']']).unwrap_or(path.len());
        &path[stop..]
    }
    let mut result = String::with_capacity(input.len());
    let mut rest = input;
    while let Some(idx) = rest.find("\\\\") {
        result.push_str(&rest[..idx]);
        let after_lead = &rest[idx..];
        // Handle JSON-escaped UNC prefix `\\\\server\\share\\...` before plain `\\server\share\...`.
        if let Some(after) = after_lead.strip_prefix("\\\\\\\\") {
            let host_end = after
                .find(|c: char| c == '\\' || c == '/' || c.is_whitespace() || matches!(c, '"' | '\'' | ',' | ')' | ']'))
                .unwrap_or(after.len());
            if host_end > 0 && after[host_end..].starts_with("\\\\") {
                result.push_str("\\\\\\\\<host>\\\\");
                result.push_str("<share>");
            rest = without_share(&after[host_end + 2..]);
                continue;
            }
            result.push_str("\\\\\\\\");
            rest = after;
            continue;
        }
        let after = &after_lead[2..];
        let host_end = after
            .find(|c: char| c == '\\' || c == '/' || c.is_whitespace() || matches!(c, '"' | '\'' | ',' | ')' | ']'))
            .unwrap_or(after.len());
        if host_end > 0 && after.as_bytes().get(host_end) == Some(&b'\\') {
            result.push_str("\\\\<host>\\");
            result.push_str("<share>");
            rest = without_share(&after[host_end + 1..]);
        } else {
            result.push_str("\\\\");
            rest = after;
        }
    }
    result.push_str(rest);
    result
}

/// Redact a single filesystem path for display or export.
pub fn redact_path(path: &Path) -> String {
    redact_text(&path.display().to_string())
}

fn redact_two_prefix_segments(
    input: &str,
    prefix: &str,
    first: &str,
    second: &str,
    sep: char,
) -> String {
    let mut result = String::with_capacity(input.len());
    let mut rest = input;
    while let Some(idx) = rest.find(prefix) {
        result.push_str(&rest[..idx]);
        result.push_str(prefix);
        let after = &rest[idx + prefix.len()..];
        let seg1_end = segment_end_allowing_spaces(after, &[sep]);
        if seg1_end == 0 {
            rest = after;
            continue;
        }
        result.push_str(first);
        let after1 = &after[seg1_end..];
        if let Some(after_sep) = after1.strip_prefix(sep) {
            let seg2_end = segment_end_allowing_spaces(after_sep, &[sep]);
            if seg2_end > 0 {
                result.push(sep);
                result.push_str(second);
                rest = &after_sep[seg2_end..];
                continue;
            }
        }
        rest = after1;
    }
    result.push_str(rest);
    result
}

fn redact_prefix_segment(input: &str, prefix: &str, placeholder: &str, sep: char) -> String {
    let mut result = String::with_capacity(input.len());
    let mut rest = input;
    while let Some(idx) = rest.find(prefix) {
        result.push_str(&rest[..idx]);
        result.push_str(prefix);
        let after = &rest[idx + prefix.len()..];
        let seg_end = segment_end_allowing_spaces(after, &[sep]);
        if seg_end == 0 {
            rest = after;
        } else {
            result.push_str(placeholder);
            rest = &after[seg_end..];
        }
    }
    result.push_str(rest);
    result
}

/// Find the end of a path segment, allowing spaces when terminated by a path separator
/// (so usernames like `Alice Smith` in `C:\Users\Alice Smith\AppData` are fully redacted).
fn segment_end_allowing_spaces(after: &str, seps: &[char]) -> usize {
    let hard_stop = after
        .find(|c: char| matches!(c, '\n' | '\r' | '\t' | '"' | '\'' | ':' | ',' | ')' | ']'))
        .unwrap_or(after.len());
    let bounded = &after[..hard_stop];
    if let Some(sep_pos) = bounded.find(|c: char| seps.contains(&c)) {
        return sep_pos;
    }
    bounded
        .find(char::is_whitespace)
        .unwrap_or(bounded.len())
}

fn redact_windows_users(input: &str) -> String {
    let bytes = input.as_bytes();
    let mut result = String::with_capacity(input.len());
    let mut i = 0;
    while i < input.len() {
        let slice = &input[i..];
        let matched = if slice.len() >= 11
            && bytes[i].is_ascii_alphabetic()
            && bytes[i + 1] == b':'
            && slice[2..].starts_with("\\\\")
            && slice[4..].to_ascii_lowercase().starts_with("users")
            && slice[9..].starts_with("\\\\")
        {
            Some(11)
        } else if slice.len() >= 9
            && bytes[i].is_ascii_alphabetic()
            && bytes[i + 1] == b':'
            && (bytes[i + 2] == b'\\' || bytes[i + 2] == b'/')
            && slice[3..].to_ascii_lowercase().starts_with("users")
            && (bytes.get(i + 8) == Some(&b'\\') || bytes.get(i + 8) == Some(&b'/'))
        {
            Some(9)
        } else {
            None
        };
        if let Some(len) = matched {
            result.push_str(&slice[..len]);
            let after = &slice[len..];
            // For Windows user roots, treat a bare trailing username (including spaces) up to the next
            // delimiter/newline as part of the username so `C:\Users\Alice Smith` never leaks `Smith`.
            let hard_stop = after
                .find(|c: char| matches!(c, '\n' | '\r' | '\t' | '"' | '\'' | ',' | ')' | ']'))
                .unwrap_or(after.len());
            let bounded = &after[..hard_stop];
            let seg_end = bounded
                .find(|c: char| c == '\\' || c == '/')
                .unwrap_or(bounded.len());
            if seg_end > 0 {
                result.push_str("<user>");
                i += len + seg_end;
            } else {
                i += len;
            }
        } else {
            let ch = slice.chars().next().unwrap();
            result.push(ch);
            i += ch.len_utf8();
        }
    }
    result
}

fn redact_key_value_token(input: &str, marker: &str) -> String {
    let mut result = String::with_capacity(input.len());
    let mut rest = input;
    while let Some(idx) = rest.find(marker) {
        result.push_str(&rest[..idx + marker.len()]);
        let after = &rest[idx + marker.len()..];
        let end = after
            .find(|c: char| c.is_whitespace() || matches!(c, '"' | '\'' | '&' | ';' | ',' | ')'))
            .unwrap_or(after.len());
        if end > 0 {
            result.push_str("[REDACTED]");
            rest = &after[end..];
        } else {
            rest = after;
        }
    }
    result.push_str(rest);
    result
}

/// Format a [`DiagnosticReport`] as readable plain text for clipboard copy or support tickets.
pub fn format_report_plain(report: &DiagnosticReport, redact: bool) -> String {
    let maybe = |s: &str| {
        if redact {
            redact_text(s)
        } else {
            s.to_owned()
        }
    };
    let mut out = String::new();
    out.push_str(&format!("Waygate Diagnostic Report — {}\n", maybe(&report.title)));
    out.push_str(&format!("Waygate: {}\n", maybe(&report.waygate_version)));
    out.push_str(&format!("Profile: {}\n", maybe(&report.profile_name)));
    out.push_str(&format!("Runtime: {}\n", maybe(&report.runtime_label)));
    out.push_str(&format!("Timestamp: {}\n", maybe(&report.timestamp)));
    out.push_str(&format!(
        "Checks: {} passed, {} warnings, {} failed\n",
        report.passed_count(),
        report.warning_count(),
        report.failed_count()
    ));
    out.push_str(&format!("\nSummary:\n{}\n", maybe(&report.explanation)));

    if !report.checks.is_empty() {
        out.push_str("\nChecks:\n");
        for check in &report.checks {
            out.push_str(&format!(
                "  [{}] {} — {}\n",
                check.status.badge(),
                maybe(&check.title),
                maybe(&check.summary)
            ));
            if let Some(detail) = &check.technical_detail
                && !detail.is_empty()
            {
                out.push_str(&format!("         Detail: {}\n", maybe(detail)));
            }
        }
    }

    if !report.technical_log.is_empty() {
        out.push_str("\nTechnical Details:\n");
        out.push_str(&maybe(&report.technical_log));
        if !out.ends_with('\n') {
            out.push('\n');
        }
    }
    out
}

/// Format a [`DiagnosticReport`] as pretty JSON with optional redaction.
pub fn format_report_json(report: &DiagnosticReport, redact: bool) -> Result<String, String> {
    if !redact {
        return serde_json::to_string_pretty(report)
            .map_err(|e| format!("Failed to serialize diagnostic report: {e}"));
    }
    let redacted = redact_report_with_roots(report, &[]);
    serde_json::to_string_pretty(&redacted)
        .map_err(|e| format!("Failed to serialize diagnostic report: {e}"))
}

/// Atomically write a formatted diagnostic report to `dest`.
pub fn export_report_to_file(
    dest: &Path,
    report: &DiagnosticReport,
    json: bool,
    redact: bool,
) -> Result<(), String> {
    let contents = if json {
        format_report_json(report, redact)?
    } else {
        format_report_plain(report, redact)
    };
    if let Some(parent) = dest.parent()
        && !parent.as_os_str().is_empty()
    {
        fs::create_dir_all(parent)
            .map_err(|e| format!("Failed to create export directory: {e}"))?;
    }
    let tmp = dest.with_extension(format!("tmp.{}", std::process::id()));
    let write_res = (|| -> std::io::Result<()> {
        let mut f = fs::OpenOptions::new()
            .create(true)
            .truncate(true)
            .write(true)
            .open(&tmp)?;
        f.write_all(contents.as_bytes())?;
        f.sync_all()?;
        Ok(())
    })();
    if let Err(err) = write_res {
        let _ = fs::remove_file(&tmp);
        return Err(format!("Failed to write diagnostic report: {err}"));
    }
    fs::rename(&tmp, dest).map_err(|e| {
        let _ = fs::remove_file(&tmp);
        format!("Failed to finalize diagnostic report: {e}")
    })
}

/// Human-friendly byte count formatter for UI display.
pub fn format_bytes(bytes: u64) -> String {
    const KIB: f64 = 1024.0;
    const MIB: f64 = KIB * 1024.0;
    const GIB: f64 = MIB * 1024.0;
    let b = bytes as f64;
    if b >= GIB {
        format!("{:.2} GiB", b / GIB)
    } else if b >= MIB {
        format!("{:.1} MiB", b / MIB)
    } else if b >= KIB {
        format!("{:.1} KiB", b / KIB)
    } else {
        format!("{bytes} B")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sample_report() -> DiagnosticReport {
        DiagnosticReport {
            title: "Launch failed during renderer initialization".into(),
            explanation: "Vulkan could not create a swapchain on this display.".into(),
            timestamp: "2026-12-21T18:30:00Z".into(),
            waygate_version: "0.2.0-dev".into(),
            profile_name: "Vanilla".into(),
            runtime_label: "ReCaver Nightly".into(),
            checks: vec![
                DiagnosticCheck {
                    id: "assets".into(),
                    title: "Game assets".into(),
                    status: CheckStatus::Passed,
                    summary: "menu.scene verified".into(),
                    technical_detail: None,
                },
                DiagnosticCheck {
                    id: "renderer".into(),
                    title: "Vulkan driver".into(),
                    status: CheckStatus::Failed,
                    summary: "VK_ERROR_INCOMPATIBLE_DRIVER".into(),
                    technical_detail: Some(
                        "Failed loading /home/alice/.local/share/waygate/engine.log".into(),
                    ),
                },
            ],
            actions: vec![RecoveryActionDescriptor {
                id: "switch_es1".into(),
                label: "Switch to OpenGL 1".into(),
                description: "Use legacy fixed-function renderer for this profile.".into(),
                primary: true,
                destructive: false,
            }],
            technical_log: "C:\\Users\\Alice Smith\\AppData\\Local\\Waygate\nAuthorization: Bearer secret123".into(),
        }
    }

    #[test]
    fn redacts_posix_macos_and_windows_paths_and_tokens() {
        let s = "err /home/alice/games/save.bin /Users/bob/Desktop/a.apk /run/user/1000/wayland-0 C:\\Users\\Charlie\\AppData\\Roaming\\Waygate token=abc123";
        let out = redact_text(s);
        assert!(!out.contains("alice"));
        assert!(!out.contains("/bob/"));
        assert!(!out.contains("1000"));
        assert!(!out.contains("Charlie"));
        assert!(!out.contains("abc123"));
        assert!(out.contains("/home/<user>/games/save.bin"));
        assert!(out.contains("/Users/<user>/Desktop/a.apk"));
        assert!(out.contains("/run/user/<uid>/wayland-0"));
        assert!(out.contains("C:\\Users\\<user>\\AppData\\Roaming\\Waygate"));
        assert!(out.contains("token=[REDACTED]"));
    }

    #[test]
    fn redacts_unicode_username() {
        let s = "open /home/José_剣/saves/slot1.dat";
        let out = redact_text(s);
        assert_eq!(out, "open /home/<user>/saves/slot1.dat");
    }

    #[test]
    fn redacts_windows_forward_slash_and_unc_paths() {
        let s = "load c:/users/Alice/Games/Swordigo and \\\\FILESERVER01\\PublicShare\\apks\\game.apk";
        let out = redact_text(s);
        assert!(!out.contains("Alice"));
        assert!(!out.contains("FILESERVER01"));
        assert!(out.contains("c:/users/<user>/Games/Swordigo"));
        assert!(out.contains("\\\\<host>\\<share>\\apks\\game.apk"));
    }

    #[test]
    fn redacts_spaced_usernames_mounted_volumes_and_custom_roots() {
        let s = "win C:\\Users\\Alice Smith\\AppData\\Local\\Waygate posix /home/Alice Smith/.local/share/waygate vol /run/media/bob/ExternalDrive/games /mnt/data/swordigo /Volumes/MyDisk/app";
        let out = redact_text(s);
        assert!(!out.contains("Alice"), "leaked Alice in: {out}");
        assert!(!out.contains("Smith"), "leaked Smith in: {out}");
        assert!(!out.contains("bob"), "leaked bob in: {out}");
        assert!(!out.contains("ExternalDrive"), "leaked volume in: {out}");
        assert!(out.contains("C:\\Users\\<user>\\AppData\\Local\\Waygate"));
        assert!(out.contains("/home/<user>/.local/share/waygate"));
        assert!(out.contains("/mnt/<volume>/swordigo"));
        assert!(out.contains("/Volumes/<volume>/app"));

        let custom = Path::new("/opt/custom-waygate-lib");
        let rooted = redact_text_with_roots(
            "assets at /opt/custom-waygate-lib/assets/vanilla-1/resources/menu.scene",
            &[(custom, "<waygate-root>")],
        );
        assert!(!rooted.contains("custom-waygate-lib"));
        assert!(rooted.contains("<waygate-root>/assets/vanilla-1/resources/menu.scene"));
    }

    #[test]
    fn redacts_bare_windows_users_escaped_json_and_json_secrets() {
        let bare = redact_text("C:\\Users\\Alice");
        assert_eq!(bare, "C:\\Users\\<user>");

        let bare_spaced = redact_text("C:\\Users\\Alice Smith");
        assert!(!bare_spaced.contains("Alice"), "got: {bare_spaced}");
        assert!(!bare_spaced.contains("Smith"), "got: {bare_spaced}");

        let json_sample = r#"{"path":"C:\\Users\\Alice Smith\\AppData\\Local","unc":"\\\\MYNAS\\Games\\Swordigo","token":"top-secret-99","api_key":"k-123"}"#;
        let out = redact_text(json_sample);
        assert!(!out.contains("Alice"), "got: {out}");
        assert!(!out.contains("Smith"), "got: {out}");
        assert!(!out.contains("MYNAS"), "got: {out}");
        assert!(!out.contains("top-secret-99"), "got: {out}");
        assert!(!out.contains("k-123"), "got: {out}");
        assert!(out.contains("[REDACTED]"));

        let win_root = Path::new("D:\\CustomRoot\\Waygate");
        let escaped_root = redact_text_with_roots(
            r#"{"root":"d:\\customroot\\waygate\\assets"}"#,
            &[(win_root, "<library>")],
        );
        assert!(!escaped_root.to_ascii_lowercase().contains("customroot"), "got: {escaped_root}");
        assert!(escaped_root.contains("<library>"));
    }

    #[test]
    fn plain_and_json_reports_respect_redaction() {
        let report = sample_report();
        let plain = format_report_plain(&report, true);
        assert!(plain.contains("[PASS] Game assets"));
        assert!(plain.contains("[FAIL] Vulkan driver"));
        assert!(!plain.contains("alice"));
        assert!(!plain.contains("secret123"));
        assert!(plain.contains("[REDACTED]"));

        let json = format_report_json(&report, true).unwrap();
        assert!(!json.contains("alice"));
        assert!(json.contains("\"passed\""));
        assert!(json.contains("\"failed\""));
    }

    #[test]
    fn report_redacts_unc_shares_and_action_fields() {
        let mut report=sample_report();
        report.actions[0].description=r"\\SyntheticHost\Private Share\data".into();
        report.technical_log=r#"{"path":"\\\\SyntheticHost\\Private Share\\games"} \\SyntheticHost\Private Share\game"#.into();
        for text in [format_report_plain(&report,true),format_report_json(&report,true).unwrap()] {
            assert!(!text.contains("SyntheticHost") && !text.contains("Private Share"),"{text}");
        }
    }

    #[test]
    fn atomic_export_writes_report_file() {
        let dir = std::env::temp_dir().join(format!("waygate-diag-test-{}", std::process::id()));
        let out = dir.join("report.txt");
        let report = sample_report();
        export_report_to_file(&out, &report, false, true).unwrap();
        let written = fs::read_to_string(&out).unwrap();
        assert!(written.contains("Waygate Diagnostic Report"));
        assert!(!written.contains("alice"));
        let _ = fs::remove_dir_all(dir);
    }

    #[test]
    fn byte_formatting() {
        assert_eq!(format_bytes(512), "512 B");
        assert_eq!(format_bytes(2048), "2.0 KiB");
        assert_eq!(format_bytes(5 * 1024 * 1024), "5.0 MiB");
    }
}
