# Caver Waygate

**The Aevora Labs desktop launcher for ReCaver.**

Keep one copy of your Swordigo assets and play several configurations without mixing their progress. Waygate launches ReCaver as a separate process, manages the active profile and talks to the engine over [RCSP v1](docs/RCSP.md).

Built with Rust and [GPUI Fast](https://github.com/longbridge/gpui-fast) 0.1.15. Licensed under [GPLv3](LICENSE).

## Platform status

| Platform | Status |
| --- | --- |
| Fedora Linux · Wayland | Nightly tested through the GPUI window on an isolated Sway desktop with software Vulkan. |
| Linux · X11 | Unverified. The Xvfb test environment lacked Vulkan presentation support. |
| Windows and macOS | Planned targets. Builds and runtime behavior are unverified. |

Nightly and Light are selectable per profile. Only Nightly has completed the integration tests.

## Getting started

Bring a trusted RCSP v1 build of ReCaver and your own Swordigo resources. The repository includes neither the engine executable nor game assets.

For a Fedora source build, use Rust 1.99 with Cargo, a working Vulkan driver and the development libraries for XCB, xkbcommon, FreeType and Fontconfig. Include `libxkbcommon-x11-devel` for X11 linking.

```sh
cargo build --locked
RECAVER_HOME=/path/to/recaver ./target/debug/waygate
```

1. Put `ReCaver-nightly` or `ReCaver-light` in the directory specified by `RECAVER_HOME`, place it beside Waygate, or drop the executable onto the window.
2. Drop an APK, ZIP or extracted resources directory onto Waygate. Extracted resources are used in place. All profiles share the selected asset source.
3. Select **Swordigo** to play without mods. Drop a trusted desktop mod folder or archive containing `mod.toml` or `mod.json` to create a separate modded profile.
4. Choose the runtime and press **Play**. Use **Stop game** to request a graceful shutdown.

**Only run trusted executables and mods.** Native code runs with your account permissions. Each imported mod gets its own profile. In **Mods**, choose **Add to copy** to combine mods in a separate profile. Toggle each mod independently before launch. Waygate checks duplicate TOML identifiers and declared native file types, including ELF architecture on Linux x86-64 and ARM64. These checks do not establish ABI compatibility. Android native libraries require a compatible desktop build.

Glass animates Horizon’s pixel sunset with ReLaunch’s skyline and frosts the panels from the rendered backdrop. Performance uses solid panels and skips the scenery. Narrow windows switch to a compact toolbar.

**Overview** selects the runtime and renderer. **Diagnostics** displays recent engine output with the newest lines first. Waygate pings the engine every five seconds while it runs.

## Store and library

Open **Store** to fetch the [Aevora catalog](https://theaevoralabs.github.io/ReCaver-SDK/mods/catalog) and [Kiwi catalog](https://raw.githubusercontent.com/lw-kizii/_/main/launcher-data/store.json). The feeds have separate caches and verification policies. Type to filter, press Escape to clear, then choose **Details** and **Install ZIP**. Installing does not run a mod.

- Aevora uses a pinned RSA public key to authenticate the catalog. Waygate checks the ZIP size and SHA-256, then compares the unpacked ID and version.
- Kiwi is a community feed with unsigned packages. Review the source before installing. Metadata and icons are fetched over HTTPS.
- **Update copy** installs a new profile and copies matching local progress and mod data. The previous profile remains intact.
- **Library** lists the vanilla profile and installed configurations. Android-only entries can appear here without being runnable. The engine still requires compatible desktop code and resources.

ZIP imports recognize mod.toml, properties.toml, mod.json, info.json, single wrapper directories and nested mods folders. The desktop launcher does not run Android DEX or translate ARM binaries.

## Saves and backups

On Linux, Waygate stores its library under `$XDG_DATA_HOME/caverwaygate`, defaulting to `~/.local/share/caverwaygate`. Each numbered profile has its own saves, data, cache and `engine.log`. The profile order in `library.json` determines which directory belongs to each entry. Avoid reordering it manually.

With the game closed, select **Back up saves** to copy the engine's Documents tree and mod data, including inventory files, into a timestamped directory inside the profile. **Restore copy** creates a new profile with the saved files and inventory. It uses the currently installed mod code. The original profile stays intact.

## Development

```sh
cargo test --locked
./target/debug/waygate import /path/to/assets /path/to/mod
./target/debug/waygate smoke
```

The smoke command starts every configured profile, checks the engine connection and requests shutdown. It runs actual mods and may write game settings. For isolated testing, set a temporary `XDG_DATA_HOME` before both import and smoke. Nightly smoke tests request Vulkan.

Run `cargo test --locked live_catalogs -- --ignored --nocapture` to fetch both live catalogs, verify packages and test installation in temporary storage. This test expects the current Co-Ops and SwCLI listings.

Waygate uses the Horizon launcher's scenery, glass components, fonts and icons. See [credits, adaptations and third-party licenses](CREDITS.md).

See the [session protocol](docs/RCSP.md) for engine flags, messages and lifecycle events.

## License

Copyright © 2026 Quantum Creeper / Aevora Labs.

Waygate is distributed under the [GNU General Public License, version 3 only](LICENSE), without warranty. Third-party components retain their respective licenses.
