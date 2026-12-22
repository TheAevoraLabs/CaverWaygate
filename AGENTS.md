# Caver Waygate

## Launcher scope and runtime compatibility

Call Waygate a general desktop launcher for Swordigo and Caver-family runtimes,
not “ReCaver’s launcher.” It provides first-class RCSP integration for ReCaver
Nightly and Light. The Linux Legacy backend is Swordfare, which supplies an
Android runtime environment for the original ARM64 Swordigo library. Keep the
launcher open to other reconstructed runtimes through explicit backend
integration; do not claim support for untested runtimes.

Keep the shared ZIP format separate from the engine API and native ABI.
ReCaver owns its SDK and exclusive APIs. Swordfare exposes stock Swordigo
behavior and its supported upstream Kiwi interfaces only. Do not document
or add a ReCaver-exclusive API shim as part of Swordfare compatibility.
ReLaunch and Swordfare sharing a team and an ARM64 target does not imply
mod compatibility. Recommend the upstream Kiwi ARM64 build, unchanged,
for Legacy and qualify it against the supported [Kiwi surface](docs/swordfare/KIWI-INSTANCES.md).

## Release is the default launcher build

Use `cargo build --locked --release --target-dir target` for routine launcher
builds. The old multi-gigabyte Cargo Debug cache was deliberately removed. Do
not recreate it by routinely running a bare `cargo build` or `cargo test`.
Use `cargo test --locked --release` for normal tests. For an issue that needs
debug assertions and source lines, use an explicit, disposable target:

```sh
CARGO_PROFILE_DEV_DEBUG=line-tables-only cargo build --locked --target-dir /path/to/scratch-target
```

The dev profile emits no debug symbols by default. Override it with
`CARGO_PROFILE_DEV_DEBUG=2` only for a specific full-symbol investigation. This policy is
for the Rust launcher, not the Swordfare runner. Do not wipe all of
`target/debug`: an installed shortcut, engine links, and Swordfare helpers
may still use files there. Locally, `target/debug/waygate` is a compatibility
symlink to `../release/waygate`, not a Debug build. Never build the dev profile
into that target tree; use an isolated target directory for diagnostics.

After launcher changes, verify the Release executable (use `waygate.exe`
on Windows). If a desktop shortcut exists, check its executable path and
report whether that exact build was smoke-tested or is stale.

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

## User-controlled compatibility

Manual external engines are user-selected executables, not signed catalog
entries. Unknown hashes, versions, and distribution sources alone are not
incompatibility. A changed or unrecorded manual engine must receive an
advisory Continue Anyway / Cancel before it is executed; approval is scoped
to the captured identity and current session. Missing optional metadata
does not authorize inventing capabilities. Report process, architecture,
protocol, and dependency failures accurately. Managed signed downloads keep
their integrity and recovery checks. Explicit consent to a one-time launch
of changed installed bytes does not approve those bytes as a signed package. An external engine can be registered
without a store or catalog. ReCaver must remain independently runnable.

Test the complete ordinary-user GUI installation path: begin with a fresh
library, import real assets and an executable through the same general file
handler as drag-and-drop, press Play, examine diagnostics, bind/select via
Engine settings, restart, and verify selected path persistence. Exercise
actual rendered dialogs, not only CLI/API tests; check wrapping, scroll,
button reachability and resizing/DPI. Distinguish detected protocol features,
recorded identity, chosen executable, and signed distribution verification.
Unknown compatibility is advisory. If protocol detection fails, the user may
explicitly open a standalone process without launcher profile paths; stop
tracking without force-killing an unmanaged application.

Import available recognized resources and soundtrack entries even when the
package lacks expected startup assets. Tell users which known startup files
are missing; allow an intentional partial selection and preserve previous
installation generations. Missing resource completeness is not an archive
safety failure. Keep archive traversal/link protections, extraction budgets,
atomic activation and verified signed catalog download integrity intact.

## Stable launcher and independent release lifecycles

Waygate 0.2.1 becomes the long-lived stable desktop launcher baseline only
after native Windows qualification of the frozen build 121 and the applicable
Linux release checks. After its release, freeze unnecessary launcher feature
development. Continue maintenance, genuine bug fixes, security corrections and
necessary compatibility work; prioritize ReCaver and Waygate Connect instead
of continuous launcher expansion.

ReCaver and Waygate have independent versions, build identities, release
cadences, downloads, update channels and qualification gates. Sharing a
distribution repository does not couple their release numbers. Do not require
a new launcher for each engine or mod update. Future engines should retain
the latest stable Waygate interface wherever practical. Preserve RCSP v1 and
existing capabilities; introduce optional, additive extensions and negotiate
them by capability, not version strings. Version/build/hash are useful
diagnostics and signed-package integrity evidence, not a manual launch allowlist.

Unknown engine versions and optional unavailable integration features must not
prevent intentional manual execution. Attempt supported integration based on
detected capabilities, otherwise explain which features are unavailable and
allow a standalone launch of the user-selected executable without invented
flags, forced session ownership or automatic process termination. Genuine
architecture, missing-file/dependency, unsafe path and signed package integrity
failures remain distinct. Preserve engine-only operation permanently: no
Waygate, store, profiles, RCSP or network service is required to run ReCaver.

Keep the store, asset registration, installation health and profile/mod/save
infrastructure data-driven and compatible with independently updated packages;
avoid hardcoded engine/mod release lists. Preserve user data and previous
installation generations during recovery and updates. Release and automatic
channel promotion are separate authorization and qualification decisions.
Never modify immutable published artifacts; keep native hardware evidence
separate from Wine or software-renderer tests.
