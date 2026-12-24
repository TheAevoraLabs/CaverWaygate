# RCSP v1

RCSP is Waygate's engine-session protocol, not a mod API. ReCaver uses it to
integrate with Waygate; Swordfare's Legacy runner implements the launcher
lifecycle for an original Android ARM64 guest. RCSP does not give that guest
access to the ReCaver SDK. See [Legacy mod compatibility](swordfare/KIWI-INSTANCES.md).

Probe user-selected trusted binaries with --capabilities-json. Managed RCSP v1 sessions require rcsp 1 and explicitMods true; ordinary standalone launch does not. Engine release numbers are not a compatibility gate. Pass --assets, --data-dir, --save-dir and --cache-dir with absolute existing directories. Pass --strict-mods even for vanilla. Repeat --mod-path in initialization order for selected mod directories. Existing asset mount ordering is retained.

--rcsp-stdio-v1 enables inherited pipes. Commands are single bytes on stdin. Send ? for pong or Q for graceful shutdown. Read stdout continuously, ignoring lines without the RCSP/1 prefix. Events are hello, ready (frame loop entered), pong, stopped and failed. The process exit status is authoritative. stderr is the engine log. No public listener or command interpreter is used.

## Native mod preflight

When an engine advertises `"nativeModPreflight": true`, Waygate passes
`--rcsp-native-mod-preflight-v1` as an explicit opt-in. A supporting engine may emit
one `RCSP/1 native-mod-warning <json>` event before initializing any mod. The
object contains `host` (display name of the current engine target) and `mods` (a
list of `id`, `name`, `targets` and `continue` fields). The latter is
`"skip-mod"` or `"skip-native"`. When present, Waygate waits for Continue
(`C`) or Exit (`Q`) and does not save that session's choice to the profile.
The engine reports `RCSP/1 cancelled` on cancellation. It must not depend on a
reply arriving forever; Waygate bounds its pending state to 125 seconds, and
smoke tests exit rather than approving incompatible mods.

Engines without this capability keep legacy RCSP v1 behavior. Game readiness
still requires the active renderer and `pong`.

## AEGIS security policy (optional V1)

After the established executable trust and capability probe, engines reporting
`"aegisPolicyV1": true` accept a per-session request through `--aegis-policy`
and `--aegis-diagnostics`. A Developer listener request is separately optional.
The signed developer credential lives only in restricted per-instance data.
The native engine independently validates authorization and reports
`RCSP/1 aegis-policy-v1 <json>`; the launcher never supplies authority.
Older engines are still launchable, but do not claim AEGIS enforcement. See
[AEGIS policy integration](AEGIS_SECURITY.md) for the complete extension contract.

## Portable mod ZIPs

Use a root `properties.toml` with a `[mod]` ID for upstream Kiwi's importer,
and package only the variants the mod actually supports:

```text
properties.toml
libraries/arm64-v8a/libexample.so
libraries/armeabi-v7a/libexample.so
libraries/linux-x86_64/libexample.so
libraries/linux-arm64/libexample.so
libraries/win32-x86_64/example.dll
libraries/win32-arm64/example.dll
libraries/macos-x86_64/libexample.dylib
libraries/macos-arm64/libexample.dylib
scripts/init.lua
```

Keep the unprefixed Android directories for existing Kiwi and ReLaunch
versions, and don't put desktop binaries directly in `libraries/`. The Lua
entry is needed only for mods that supply Lua. When a mixed mod's Lua or
assets can run independently of its native library, declare that explicitly:

```toml
[entry]
native_optional = true
```

Without this declaration, Continue skips the whole incompatible mod. With it,
Continue keeps the mod's Lua and assets if present, without its native
features. Older desktop directory names are still accepted. A shared ZIP
layout does not make native binaries or APIs interchangeable between OSes,
architectures, or engines.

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
