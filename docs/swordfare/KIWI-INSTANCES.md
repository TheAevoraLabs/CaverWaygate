# Kiwi mods in Waygate Legacy

Install the Kiwi ZIP in Waygate's Store or import it like any other Waygate
mod. Select the installed instance and choose Legacy in Engine settings.
Keep only mods compatible with the selected backend enabled. Confirm the
save and native-code notice, then use the same Play button. Nightly and
Light continue to use ReCaver's own loader. No stock assets are copied and
the APK is not needed at launch if its stock ARM64 engine is already retained.

Waygate passes enabled installed packages in profile order. For Kiwi
`resources/`, the first enabled override wins, then stock. Both AssetManager
opens and direct resource-file lookups use that order. Kiwi MP3 overrides use
that same profile order and fall back to stock music. The asset roots are
read-only to the guest. Saves still use the selected instance's save folder;
back up before switching engines. Stock saves and private runtime files never
become mod asset roots. Store updates preserve backend choice and disabled
mods by installed folder name.

Legacy takes ARM64 from `libraries/arm64-v8a/` when present, otherwise
`libraries/`. It supports eight ARM64 libraries across the instance and
32 resource roots. File order inside a mod is lexical; required library
dependencies initialize before their callers. Missing or unsupported inputs
fail instead of silently launching unmodded. Host-native desktop libraries
are never substituted into the Android guest.

For a controlled check with disposable saves:
`waygate smoke-swordfare-profile --trust-installed-mods`. Use this only for
packages you trust. Without the flag, the diagnostic runs vanilla.
The prototype CLI remains a separate test path with separate state.

Selected Kiwi packages also have read-only package files and private,
per-instance writable `data/` and `saves/`. Supported Android Kiwi path
aliases resolve to those mounts; disabled packages are not mounted.

Not full Kiwi parity: [scoped gameplay hooks](GAMEPLAY-HOOKS.md) are available,
but arbitrary native hooks, APK Java code, and the Kiwi Lua
Files/ExternalFiles layer and merged directory enumeration are not provided
by this handoff. A ZIP can install successfully but still
require one of those capabilities. Native Windows remains unqualified.
See [upstream audit and developer preview](KIWI-PREVIEW.md).


## Linux verification

On the Fedora Yoga, Debug and Release launched the same imported test
instance using its retained stock ELF. The verified fixture loaded two
Android ARM64 libraries and their lifecycle callbacks, resolved its
`menu.scene` override, rendered 120 frames and exited with destructor
cleanup. Disabling that ZIP in the same instance removed both libraries and
the override on the next launch. The test used disposable saves. Offline
Store import/update, layered resources, music precedence and playback, and
guest file permissions were also tested. The unchanged community
[RLSwordigo Kiwi ARM64 package](RLSWORDIGO-COMPAT.md) was separately
qualified on Fedora for hook installation, carousel, map, Armory,
Inventory and mod-data persistence on a disposable save.
