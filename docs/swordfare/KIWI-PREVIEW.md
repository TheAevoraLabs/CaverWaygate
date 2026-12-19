# Kiwi compatibility: restricted developer preview

Reference: [Kiwi Launcher 10.0 source, 2ce3a7e](https://github.com/lw-kizii/launcher/tree/2ce3a7e3c437c506b6045f6705954375d7bd3015).
The reference launcher is GPL-3.0; the separately listed Lua and GlossHook
notices are MIT. Swordfare implements its own package and guest lifecycle
code; it does not vendor or execute the launcher.

## Implemented

- Select a ZIP explicitly. Validate its root `properties.toml` with `[mod] id`.
  Prefer `libraries/arm64-v8a/` with flat `libraries/` fallback; reject unsafe
  paths, physical duplicates, invalid ELF and unbounded staging.
- Allow an asset-only package, or one Android ARM64 native library. The
  staged resources have priority over vanilla and below the optional
  global overlay. Both Android asset streams and the shared virtual file
  descriptor bridge use pinned, read-only resource roots. State never
  aliases one of these roots.
- Load selected native code inside Dynarmic, not with host `dlopen`.
  Apply ordinary AArch64 RELA, then run declared constructors and optional
  `mod_init`. The only accepted unresolved guest imports are the existing
  audited C memory/string, numeric and math functions. Packed relocations,
  module dependencies not satisfied by this boundary, additional native
  libraries, arbitrary hooks, Android Java UI and hot unload are unsupported.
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

This is not general Kiwi compatibility. Neither an existing third-party
Kiwi native mod nor a GlossHook-dependent mod has been qualified.
