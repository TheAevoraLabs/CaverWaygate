# RCSP v1

RCSP is Waygate's engine-session protocol, not a mod API. ReCaver uses it to
integrate with Waygate; Swordfare's Legacy runner implements the launcher
lifecycle for an original Android ARM64 guest. RCSP does not give that guest
access to the ReCaver SDK. See [Legacy mod compatibility](swordfare/KIWI-INSTANCES.md).

Probe trusted binaries with --capabilities-json. Require rcsp 1 and explicitMods true. Pass --assets, --data-dir, --save-dir and --cache-dir with absolute existing directories. Pass --strict-mods even for vanilla. Repeat --mod-path in initialization order for selected mod directories. Existing asset mount ordering is retained.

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
