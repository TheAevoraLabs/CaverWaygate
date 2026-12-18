# Caver Waygate

## Always build both Debug and Release

After any change that affects the launcher, build both profiles from the same
final source tree before reporting completion. Run these commands from the
repository root.

```sh
cargo build --locked --target-dir target
cargo build --locked --release --target-dir target
```

Verify that `target/debug/waygate` and `target/release/waygate` are current
(use `waygate.exe` on Windows). If you build in a separate directory, copy each
successful build to its matching path above. Keep Debug and Release distinct.

If a desktop shortcut exists, check its executable path and launch that exact
binary for a smoke test. Report both build results, the executable tested and
any stale shortcut or failed verification.

## Keep Linux runtime links current

Follow the runtime synchronization rule in `../CaverEngine/AGENTS.md` after
rebuilding ReCaver or recreating Waygate's target directories. Both Debug and
Release use symlinks named `ReCaver-nightly` and `ReCaver-light` pointing to
the matching executables in `../CaverEngine/linux/out/` relative to the
Waygate project root. Verify the saved engine paths and session capabilities.
Keep custom runtime selections intact.

## Windows checks

Keep Windows outputs under target/x86_64-pc-windows-msvc/{debug,release}
when cross compiling. Run tools/session_smoke.py as described in README.md
with both current libc++ engines and matching SDL3.dll. Keep test profiles
isolated. Record Wine and native Windows checks separately. The local
gpui-fast-windows patch allows startup without Direct Manipulation and
embeds HLSL for portable Debug and cross builds.

## Desktop distribution

Use the README publisher workflow. Keep the Waygate version, release-build
and local counter independent of ReCaver. Use a separate desktop.sqlite and
the update/desktop namespace. Never commit credentials or publish a draft or
promotion without explicit approval. Run the offline publisher, asset and
session tests with disposable state. Preserve custom external engines and
keep assets, profiles, mods and saves outside staging and replacement paths.
Validate both channel pins against the ReLaunch public PEMs when rotating keys.
