# SRE Kiwi package intake (data only)

Standalone, not connected to Waygate or a runtime. Pass a user-selected ZIP
to stage_kiwi_zip and retain StagedPackage while its private directory is
needed. Dropping it removes staging. No package executable is loaded.

Layout reference: [Kiwi Launcher 10.0 at 2ce3a7e](https://github.com/lw-kizii/launcher/tree/2ce3a7e3c437c506b6045f6705954375d7bd3015).
No upstream code is copied.

Requires root properties.toml with a path-safe [mod] id. Stages resources/
and direct ARM64 libraries; libraries/ is a fallback only if the ABI
directory is absent. Replacement engines, saves, other ABIs, and unknown
root files are ignored. ELF checking verifies format only, not trust, Android
linkage, safety, or permission to run.

Limits: 4096 entries, 256 MiB archive and staged total, 64 MiB per selected
entry, and 64 KiB metadata. Split or ZIP64 archives are not supported.

Synthetic tests: cargo test --locked --offline.

Dev-only plan helper:

    cargo run --locked --offline -- --write-plugin-plan /absolute/path/to/trusted-preflight mod.zip

Requires exactly one selected ARM64 library and inherits the preflight parser's
stdout/stderr. Staging stays alive until the parser exits, then is removed.
Use only a trusted preflight executable. This command does not execute any
package content or launch a guest.

Opt-in developer previews for a trusted local parser and guest runner:

    sre-package --run-kiwi PREFLIGHT RUNNER ZIP STOCK_ELF_OR_APK STOCK_ASSETS FRESH_STATE
    sre-package --smoke-kiwi PREFLIGHT RUNNER ZIP STOCK_ELF_OR_APK STOCK_ASSETS FRESH_STATE

Use an absent state directory under an existing parent, or an empty private
directory (0700 on Unix). This writes a mod-ID marker and creates isolated
files/ and cache/ directories; it will not reuse state from an earlier run.
Zero selected ARM64 libraries gives an asset-only preview. Up to eight
libraries can be planned by preflight before running. Slot order is
deterministic from staged paths, not a declaration of dependency order.
The runner receives SWORDF_DEV_PLUGIN_DIR with numeric .plan files and an
advisory slots.tsv path inventory. For a single library it also receives the
legacy SWORDF_DEV_PLUGIN_PLAN, which the runner must ignore if it understands
the directory. Total plugin-plan bytes are capped at 128 MiB.
The stock plan goes to runner stdin only after its parser succeeds.
Pass Waygate’s retained stock `libswordigo.so` and shared resources
directory directly, or an APK/staged asset root for older developer
workflow. A direct resources root contains `menu.scene`. The helper clears
inherited overrides and live save/display session variables; the selected
package has distinct writable state and a temporary read-only overlay.
Both plans and staged resources live only until the runner exits.
Preview passes package data to the supplied guest runner, so use only a
trusted runner and a package you have chosen to run.
