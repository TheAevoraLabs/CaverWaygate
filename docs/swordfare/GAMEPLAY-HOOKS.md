# Swordfare Legacy gameplay-hook compatibility

Waygate does not patch its own process or attach to other processes. Its
Legacy sidecar maps an installed ARM64 mod into the same guest as the verified
Swordigo 1.4.13 build 49. The guest loader resolves supported GlossHook and
ProHook imports directly. It does not execute copies of the two shim libraries
shipped with a Waygate ZIP. Nightly, Light and Android's own mod loaders are
unchanged.

The implemented API covers stock-library discovery and selected symbols,
entry detours by symbol/address/offset, the synchronous install callback, an
original continuation, and enable/disable/delete. The [embedded stock index](STOCK-SYMBOL-INDEX.md)
resolves actual exported symbols. Detours are eligible only at verified,
typed executable stock function entries, including stock JNI exports,
not at arbitrary addresses. Each mod's
replacement/callback must be executable code belonging to that mod. Hooks
stack in registration order. An old-function pointer calls the nearest
earlier enabled hook, and the pristine pointer bypasses the stack.
Unsupported imports fail at load time; unsupported targets return failure.
The same index supports the verified touch, overlay, scene-view and
controller lifecycle entry points used by Gesty. Module handles are guest tokens, not
host pointers, and the stock module stays resident until exit.

The guest CPU intercepts the approved entry without rewriting instruction
bytes or making any executable pages writable. Calling the original
executes the first instruction at its original PC and resumes immediately
after its real control transfer, preserving the guest's general and vector
registers. Deleting a hook restores future dispatch while previously issued
original-call tokens remain valid until session teardown. The runner and
CPU share a 1,024-install lifetime budget; it counts chain members and
previously issued continuations, not just distinct currently hooked addresses.

This is intentionally not the full Android hook library: no foreign-process
lookup, host or raw guest memory patching, instruction generators, internal
register/branch hooks, GOT/PLT modification, delayed linker hooks, or native
hot unload. No promise is made for mods that statically
embed another hook engine or depend on unaudited offsets.

Test it with `bash swordfare/sre/test-gameplay-hooks-local.sh RUNNER PREFLIGHT
STOCK_ELF RESOURCES_DIR` on Linux. The fixture uses Android ARM64 and checks
GlossHook lookup, a ProHook alias, callbacks, the original call, disable,
reenable, delete, and chaining against the stock Vector2 angle function.
It also exercises 160 install/delete cycles with callbacks and verifies
that a real stock JNI function is hookable while an unknown name is rejected.
The same fixture passed through Waygate's Debug and Release ZIP-import and
Legacy-launch paths on Fedora. It rendered 120 stock frames and shut down
cleanly with disposable saves. The included
shim fixture exists only to create the ELF dependency and traps if called.
No original game files are embedded in the tests.


## Gesty compatibility

The guest supplies the required Android library identities and resolves
approved imports individually. Gesty's dynamic lookup of libGlossHook.so
uses an in-guest token and never loads a host library. Missing third-party
dependencies and incompatible relocations still fail normally.

The installed Gesty v2 ARM64 mod was tested through normal Waygate package
import and the Legacy smoke launch in Debug and Release on Fedora. The
mod reported both the UI-hide and gesture hooks ready, rendered 120 frames
and shut down using disposable saves. Individual in-game gestures were not
play-tested.
