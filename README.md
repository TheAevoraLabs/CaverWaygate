# Caver Waygate

**Aevora Labs’ desktop launcher for Swordigo and Caver-family runtimes.**

Waygate manages shared Swordigo assets, profiles, saves, and mod ZIPs independently of the engine. Waygate and ReCaver have independent release lifecycles. The stable launcher uses capability detection rather than requiring a matching engine version; manual standalone execution remains available. See [the release compatibility contract](docs/RCSP.md#stable-launcher-and-independent-release-lifecycles) and [engine trust and signed identities](docs/ENGINE_TRUST.md). ReCaver Nightly and Light are first-class backends with [RCSP v1](docs/RCSP.md) integration. The Linux **Legacy** backend uses **Swordfare**, a reconstruction of the Android runtime environment, to run the original Android ARM64 `libswordigo.so`. Other engine reconstruction projects can be integrated as backends in the future; they are not automatically supported.

Built with Rust and [GPUI Fast](https://github.com/longbridge/gpui-fast) 0.1.15. Licensed under [GPLv3](LICENSE).

## Platform status

| Platform | Status |
| --- | --- |
| Fedora Linux · Wayland | Nightly tested through the GPUI window on an isolated Sway desktop with software Vulkan. |
| Fedora Linux · X11 | Launcher UI, Nightly OpenGL 3.3 and Light OpenGL ES 1.1 tested in Xvfb. Vulkan sessions were tested separately on Wayland. |
| Windows x64 | MSVC builds. Session tests under Wine. Native graphics, input and audio require Windows QA. |
| macOS | Unverified. |

Nightly, Light, and Legacy are selectable per profile. Nightly and Light completed Fedora session smoke tests. Swordfare Legacy is currently supported on Linux only.

## Getting started

Bring your own Swordigo resources. Until signed desktop catalogs go live, use a trusted local RCSP v1 ReCaver build. The repository includes neither the engine executable nor game assets.

For a Fedora source build, use Rust 1.99 with Cargo, a working Vulkan driver and the development libraries for XCB, xkbcommon, FreeType and Fontconfig. Include `libxkbcommon-x11-devel` for X11 linking.

```sh
cargo build --locked --release --target-dir target/waygate-builds
RECAVER_HOME=/path/to/recaver ./target/waygate-builds/release/waygate
```

1. In **Settings → Engine & display**, pick Nightly or Light. Managed mode supports a local copy or a signed catalog install. External mode lets you register a trusted executable at its current path. Registration runs its capability probe. Waygate also discovers standard filenames beside the launcher or in `RECAVER_HOME`.
2. Choose **Import Swordigo APK — Recommended** for an APK, APKM, XAPK or APKS bundle, or **Select existing assets directory** for extracted resources. Extracted resources are used in place. All profiles share the selected asset source.
   If an APK or split bundle contains the verified stock ARM64 engine, Waygate keeps it for Legacy. If not, assets still import; choose the stock `libswordigo.so` separately with **Import** or the Legacy engine picker. Existing assets do not need to be reimported.
3. Select **Swordigo** to play without mods. Drop a trusted desktop mod folder or archive containing `mod.toml` or `mod.json` to create a separate modded profile.
4. Choose the runtime and press **Play**. Use **Stop game** to request a graceful shutdown.

**Only run trusted executables and mods.** Native code runs with your account permissions. Each imported mod gets its own profile. In **Mods**, choose **Add to copy** to combine mods in a separate profile. Toggle each mod independently before launch. Waygate checks duplicate TOML identifiers and declared native file types, including ELF architecture on Linux x86-64 and ARM64. These checks do not establish ABI compatibility. Nightly and Light require a compatible desktop build; Legacy has a separate Android ARM64 guest loader on Linux.

The fixed-size, borderless window has its own title bar, minimize and close controls, and a Settings page. Frosted glass only changes the panels; the ReLaunch dusk artwork remains visible with solid panels. Background animation can be turned off independently. **Settings → Engine** edits the selected profile’s native settings. New Nightly profiles start on Vulkan, and Waygate reports failures instead of accepting an OpenGL fallback. Use **Settings → Launcher** for appearance and desktop shortcuts. See the [engine settings reference](docs/engine-settings.md) for platform differences.

**Settings → Desktop shortcut** adds Waygate to the current user’s app menu (GNOME/KDE and other freedesktop desktops) or Windows Start menu. On macOS, open a packaged `Caver Waygate.app` to add it to your personal Applications folder. Register from the location where you plan to keep the launcher; if you move it, run the shortcut action again from the new location.

**Log** displays recent engine output with the newest lines first. Waygate pings the engine every five seconds while it runs.

## Store and library

Open **Store** to fetch the [Aevora catalog](https://theaevoralabs.github.io/ReCaver-SDK/mods/catalog) and [Kiwi catalog](https://raw.githubusercontent.com/lw-kizii/_/main/launcher-data/store.json). The feeds have separate caches and verification policies. Type to filter, press Escape to clear, then choose **Details** and **Install ZIP**. Installing does not run a mod.

- Aevora uses a pinned RSA public key to authenticate the catalog. Waygate checks the ZIP size and SHA-256, then compares the unpacked ID and version.
- Kiwi is a community feed with unsigned packages. Review the source before installing. Metadata and icons are fetched over HTTPS.
- **Update copy** installs a new profile and copies matching local progress and mod data. The previous profile remains intact.
- **Library** lists the vanilla profile and installed configurations. Legacy can run compatible Kiwi ARM64 libraries, resources and music from the same instance on Linux; Nightly and Light use ReCaver's host-native loader. See [Legacy compatibility and limits](docs/swordfare/KIWI-INSTANCES.md).

ZIP imports recognize mod.toml, properties.toml, mod.json, info.json, single wrapper directories and nested mods folders. Waygate does not run Android DEX.

### Same mod ZIP format, different runtime APIs

| Runtime | What mods can target |
| --- | --- |
| **ReCaver Nightly / Light** | The ReCaver SDK and engine APIs, including ReCaver-exclusive features. Native code must match the desktop host and the targeted engine build. |
| **Swordfare Legacy (Linux)** | Original Swordigo's ARM64 APIs plus the supported subset of upstream Kiwi's mod interfaces. Native code must target Android ARM64 and work against stock Swordigo. **No ReCaver-exclusive APIs are available.** |

ReLaunch and Swordfare come from the same team, but **ReLaunch ARM64 is not a Swordfare compatibility label**. ReLaunch runs ReCaver on Android; a mod built for it can call ReCaver-only APIs that do not exist in the original engine. The ZIP may import, but that does not make its code compatible. For Legacy, **use the upstream Kiwi ARM64 edition as-is**, where supported. Mod authors can ship separate tested builds in the same ZIP when they have distinct target directories, or publish separate ZIPs when Kiwi and ReLaunch builds would occupy the same ARM64 path. See the [Kiwi compatibility guide](docs/swordfare/KIWI-INSTANCES.md).

## Saves and backups

On Linux, Waygate stores its library under `$XDG_DATA_HOME/caverwaygate`, defaulting to `~/.local/share/caverwaygate`. Each numbered profile has its own saves, data, cache and `engine.log`. Waygate preserves a profile’s storage directory when a different profile is removed. Avoid reordering entries in `library.json` manually; older entries may still use implicit numbering.

With the game closed, select **Back up saves** to copy the engine's Documents tree and mod data, including inventory files, into a timestamped directory inside the profile. **Restore copy** creates a new profile with the saved files and inventory. It uses the currently installed mod code. The original profile stays intact. **Delete profile** removes the selected instance from the library after confirmation and moves its files to `deleted-profiles/`; shared assets and engines are not removed.

## Development

Use Release for routine launcher builds and tests. It uses size optimization,
ThinLTO, and symbol stripping, and keeps panic unwinding.

```sh
cargo build --locked --release --target-dir target/waygate-builds
cargo test --locked --release --target-dir target/waygate-builds
./target/waygate-builds/release/waygate import /path/to/assets /path/to/mod
./target/waygate-builds/release/waygate smoke
```

Full-symbol Debug is for targeted investigations only. See [the build
policy](AGENTS.md#release-is-the-default-launcher-build) for a lean diagnostic build
and [release measurements](docs/release-builds.md) for benchmark results.

The smoke command starts every configured profile, checks the engine connection and requests shutdown. It runs actual mods and may write game settings. For isolated testing, set a temporary `XDG_DATA_HOME` before both import and smoke. Nightly smoke tests request Vulkan.

Run `cargo test --locked --release live_catalogs -- --ignored --nocapture` to fetch both live catalogs, verify packages and test installation in temporary storage. This test expects the current Co-Ops and SwCLI listings.

Waygate adapts Horizon's glass rendering and uses its fonts and icons. See [credits, adaptations and third-party licenses](CREDITS.md).

See the [session protocol](docs/RCSP.md) for engine flags, messages and lifecycle events.

### Release builds without Swordfare

Use `cargo build --locked --release --no-default-features` for Linux and
the same `--no-default-features` option for the Windows build. This excludes
the embedded Swordfare preflight implementation, hides Legacy in the engine
picker, and leaves Nightly and Light available. Do not package Swordfare
helpers with these builds. An existing Legacy profile keeps its settings and
can switch to Nightly or Light without reimporting its assets.

### Windows x64

Use the MSVC Rust toolchain, Visual Studio C++ build tools and a Windows SDK
with FXC for native Release builds. Run `cargo build --locked --release`. Install the x64 Visual C++ runtime on the
destination. Keep SDL3.dll beside the matching libc++ ReCaver-nightly.exe
and ReCaver-light.exe. Set RECAVER_HOME to that folder or place them beside
waygate.exe. Waygate uses %LOCALAPPDATA%\Aevora\CaverWaygate\data.

Run `tools/windows-cross.sh --release` with the
following prerequisites. Set RECAVER_SOURCE for a checkout outside ~/CaverEngine.

For Linux cross builds, install the x86_64-pc-windows-msvc Rust standard
library. Use clang-cl and llvm-lib for the target CC, CXX and AR, lld-link as
Cargo's target linker and llvm-rc on PATH. Supply the CRT, UCRT, shared and
UM include paths in target CFLAGS and CXXFLAGS, and the CRT, UCRT and UM x64
library directories via target Rust flags (-Lnative). ReCaver's
windows/build/msvc-sysroot supplies these directories. Add
`--target x86_64-pc-windows-msvc` to the Cargo command. Debug and
cross builds embed the generated HLSL and compile it on the destination.

Run `python tools/session_smoke.py LAUNCHER ENGINE_DIR RESOURCES` in a
fresh Windows test account, or add `--wine /path/to/wine64` on Linux with
a disposable initialized WINEPREFIX. The script creates a test library,
refuses an existing directory and leaves Windows logs for inspection.
Linux runs use temporary XDG data. Check both editions, the Lua probe,
renderer, ping and clean exit. Separately exercise the GPUI window on Windows.

## Assets and installations

Waygate imports the assets present in a user-supplied game archive or folder.
Android `assets/resources/` becomes `resources/`, and
`res/raw/music_<track>.mp3` or `.ogg` becomes `music/<track>.<ext>`.
Split APKs are read by content. Missing files, including music, do not block
an import. Launching still depends on the assets the engine actually needs.
Unsafe archive entries and conflicting paths are rejected.
An import switches the saved path only after validation. Existing folders stay
in place. Old generations remain available for manual recovery.

Use `waygate import PATH`, `waygate register-engine PATH` or
`waygate manage-engine PATH` for local setup. The latter copies the executable
and the Windows SDL3 DLL. Existing library selections migrate to external mode.
Managed mode checks the selected edition on first Play each session. An installed
or discovered executable remains usable if the feed is offline. External mode
skips engine downloads. Profiles, settings, saves and mods live outside package
directories. Stop the game before changing installations. Use the stable or
beta buttons in Engine & display for both products. Launcher updates are manual.
Close the launcher within 120 seconds after staging. The staged executable
waits for the session lock, keeps a sibling hard-link backup, replaces the
launcher, checks its version command and restarts it. Installation needs a
writable directory supporting hard links and the standard executable name.
Keep the previous binary until you have checked GPUI startup. With Waygate
closed, rename the previous binary back to the standard name for manual recovery.

## Publisher workflow

Waygate takes its semantic version from Cargo.toml. Increment `release-build`
for each distributed launcher build, including prereleases. The locked
`.waygate-build` counter gives local builds a checkout-specific absolute number.
The publisher sequence is separate. For an official build set
`WAYGATE_DISTRIBUTION=beta` or `stable` before Cargo runs. Check
`waygate --version-json` on the target platform. Supply the release build,
not the checkout counter, to reserve. ReCaver uses its own version and
monotonically increasing engine build. Do not reuse another checkout's local
counter as a global release sequence.

Run from CaverWaygate with Python 3.11+, OpenSSL and the sibling CaverEngine
checkout (or set `RECAVER_SOURCE`). The publisher imports the ReLaunch signing,
verification and GitHub utilities. Back up the separate desktop SQLite database
and adjacent packages. Keep the channel key outside both repositories.
The following example is for a beta Linux launcher. Substitute the
**sequence printed by reserve** for N. For an engine use product recaver,
edition nightly or light and the corresponding ReCaver executable. Use
windows-x86_64 for Windows and include SDL3.dll and LICENSE-LLVM.txt with each
Windows engine. Include applicable notices using LICENSE*.txt filenames.
Never package vanilla assets or profile data.

```sh
export LEDGER="$HOME/.local/state/caver-waygate/publisher/desktop.sqlite"
python3 tools/desktop_release.py reserve waygate --ledger "$LEDGER" \
  --channel beta --platform linux-x86_64 --edition launcher --version 0.1.0 --build 1
python3 tools/desktop_release.py package waygate --ledger "$LEDGER" --sequence N \
  --files target/release/waygate
python3 tools/desktop_release.py inspect waygate --ledger "$LEDGER" --sequence N
python3 tools/desktop_release.py seal waygate --ledger "$LEDGER" --sequence N --key "$CHANNEL_KEY"
```

Inspect checks ZIP contents and executable architecture. Verify the actual
version, license inventory, RCSP capabilities and smoke results separately
before sealing. Signing checks the pinned ReLaunch channel public key.
Each product reserves its own sequence across channels, platforms and editions.
The client pins the channel key, checks catalog expiry, sequence and build
floors, verifies package size and SHA-256, then probes the staged executable.
Catalog paths on the SDK gh-pages branch are
`update/desktop/PRODUCT/CHANNEL/PLATFORM/EDITION/catalog`. Release tags use
`desktop-PRODUCT-CHANNEL-ARTIFACT` and assets use `SHA256.zip`.

Only after explicit authorization for each network write, use the same
product, ledger and sequence with action `draft` and then `promote`, adding
`--approve-network-write` to each. Configure gh for TheAevoraLabs/ReCaver-SDK
and enable immutable releases first. Promotion makes the release public and
updates the matching Pages file. After deployment run `verify-live` with the
same product, ledger and sequence. Before 28-day expiry use `renew` or
`withdraw` with the latest signed sequence and `--key`. Promote the new
sequence separately after approval. Withdrawal stops future downloads and
does not uninstall an existing build. Keep Android paths and ledgers unchanged.

### Offline QA

```sh
cargo test --locked
python3 tools/test_desktop_release.py
python3 tools/asset_smoke.py target/debug/waygate /path/to/original-swordigo.apk
python3 tools/session_smoke.py target/debug/waygate /path/to/engines /path/to/resources
```

Asset smoke uses Linux temporary storage and synthetic partial APKs and split
bundles. Supply an original APK to check its extracted files too. The publisher test uses a disposable key and ledger on Linux.
Live distribution verification requires an approved release.

## License

Copyright © 2026 Quantum Creeper / Aevora Labs.

Waygate is distributed under the [GNU General Public License, version 3 only](LICENSE), without warranty. Third-party components retain their respective licenses.
