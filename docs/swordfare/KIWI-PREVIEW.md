# Kiwi compatibility: restricted developer preview

Reference: [Kiwi Launcher 10.0 source, 2ce3a7e](https://github.com/lw-kizii/launcher/tree/2ce3a7e3c437c506b6045f6705954375d7bd3015).
The reference launcher is GPL-3.0; the separately listed Lua and GlossHook
notices are MIT. Swordfare implements its own package and guest lifecycle
code; it does not vendor or execute the launcher.

## Implemented

- Select a ZIP explicitly. Validate its root `properties.toml` with `[mod] id`.
  Prefer `libraries/arm64-v8a/` with flat `libraries/` fallback; reject unsafe
  paths, physical duplicates, invalid ELF and unbounded staging.
- Allow an asset-only package, or up to eight Android ARM64 native libraries. The
  staged resources have priority over vanilla and below the optional
  global overlay. Both Android asset streams and the shared virtual file
  descriptor bridge use pinned, read-only resource roots. State never
  aliases one of these roots.
- Load selected native code inside Dynarmic, not with host `dlopen`.
  Apply ordinary AArch64 RELA and validate all selected dependencies before
  executing any module. Run constructors and optional `mod_init` in
  dependency order. Imported functions can come from declared modules,
  the audited C memory/string, numeric and math gates, or the exact
  stock Vector2 ABI entry in [SRE-SDK.md](SRE-SDK.md). Packed relocations,
  arbitrary hooks, Android Java UI and hot unload are unsupported.
- The dev helper cleans private staging at session exit and requires a new
  separate state directory. A failed import stops before invoking plugin code.

## Verification

On Fedora Yoga, a synthetic Kiwi ZIP with a real Android ARM64 ELF used
the guest `malloc` and `free` bindings from `mod_init`, produced the expected
fixture value, then the original Swordigo application presented 120 frames
and shut down normally. Stock title texture resolution hit the selected
overlay twice. The private visual fixture reused an original stock texture
and was not committed; data-only tests independently verify precedence and
denial of traversal, symlinks, writes and state overlap.

A two-library fixture built with Android NDK r27d/API 24 verified DT_NEEDED,
symbol relocation, and dependency constructor ordering even though the
dependent was first in ZIP sort order. Both guest callbacks returned and
stock rendered 120 frames before a clean exit at the Compact window size.
A separate r27d fixture compiled against the ReCaver SDK Vector2 header
called the fingerprinted stock Angle implementation successfully.

### Hook boundary

Kiwi's `core/hook.c` wraps GlossHook around native `dlopen` and tracks
installation handles to support teardown. Its `ml/assets_hooks.c` and
`ml/saves_hooks.c` intercept services that Swordfare already owns. Do not
copy the host patching, signal-based cleanup, flat cache clearing, or
global symbol search into this guest loader. Use explicit runner-owned service overrides and
[typed guest update callbacks](SRE-SDK.md), with per-module ownership
and process-exit cleanup. A general GlossHook/inline hook ABI and
`mod_unload` are not implemented. Unresolved hook imports fail before
any guest constructor executes; do not replace them with success stubs.

This is not general Kiwi compatibility. Neither an existing third-party
Kiwi native mod nor a GlossHook-dependent mod has been qualified.
