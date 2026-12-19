# Swordfare Linux bootstrap

Swordfare is an opt-in compatibility runtime for the unmodified Swordigo
1.4.13 build 49 Android ARM64 library. Native ReCaver remains Waygate's
default. This checkpoint provides a package preflight and mapped image,
not a playable backend.

## Development checks

From the Waygate repository, point `PACKAGE` to a local original package.
No game files are shipped, extracted to disk, or added to the Waygate
library. APK, APKS, APKM and XAPK are supported as input formats.

```sh
manifest=swordfare/preflight/Cargo.toml
CARGO_TARGET_DIR=$(mktemp -d)
export CARGO_TARGET_DIR
cargo test --locked --manifest-path "$manifest"
cargo run --locked --manifest-path "$manifest" -- "$PACKAGE"
cargo run --locked --manifest-path "$manifest" -- --list-imports "$PACKAGE"
bash swordfare/cpu/test-local.sh
set -o pipefail
cargo run --locked --manifest-path "$manifest" -- --vector2-probe-bytes "$PACKAGE" |
    bash swordfare/cpu/test-local.sh --vector2-probe-bytes
```

The successful stock APKM run mapped three ELF LOAD segments into a zero-filled
6,634,080-byte guest image. It applied 2,018 base-relative and 22,093 local-symbol
relocations, leaving 264 relocation entries for 263 distinct imported names.
Local definitions currently bind to the pinned image; general symbol
interposition and import version resolution are not implemented. Nothing
calls into initialization while those entries are unresolved. A separate fixed
probe did execute one unmodified stock routine under Dynarmic: the Vector2
constructor from Vector3 copied x/y, preserved its source and destination
guard bytes, and returned correctly. This is an instruction-path smoke test,
not engine initialization.

The developer CPU smoke uses the already-built Dynarmic 6.7.0 from a local
SwordfareNeo installation; the script accepts explicit toolchain and library
paths. It does not link the historical launcher. Its source tree lacks revision
metadata, so this is not a reproducible release dependency pin. Establish
a pinned upstream build plus notices before turning Swordfare on by default or
distributing a runner. The historical checkout and engine source are reference
only; neither is modified or required by the standalone package preflight.

## Next boot gate

1. Resolve the exact import inventory into explicit guest services; leave
   unsupported calls unresolved with a named diagnostic. In particular,
   model Android/Bionic structs and ownership rather than exposing arbitrary
   host library calls. The ELF declares OpenAL Soft, zlib, GLES 1, EGL, and
   Android/log/dl/libc/libm dependencies.
2. Give one runner process ownership of address ranges, stack, TLS, JIT, asset
   handles and private save/cache roots. Populate the import table, then run
   the 26 initializer pointers from the real ELF. Guard each transition with
   clear error reporting. Do not blindly inherit Neo's binary patches.
3. Corroborate JNI sequencing against the original wrapper and IDA evidence.
   Neo's successful headless trace called setFilesDir, setCacheDir,
   setAssetManager, handleApplicationLaunch, initMusicPlayer,
   setupNativeInterface, setupApplication and setApplicationViewSize, in that
   order after dynamic initialization. This is a reference trace, not proof
   that the new runner has reached it.
4. Bring up SDL3, vanilla GLES-compatible rendering, audio and input. Qualify
   an actual fresh save, gameplay, scene transitions and shutdown on Linux.
   Keep the eventual Rust/C FFI separate from the existing process protocol.

SRE and Kiwi plugins are deferred until vanilla gameplay is stable. The
[Kiwi Launcher reference revision](https://github.com/lw-kizii/launcher/commit/2ce3a7e3c437c506b6045f6705954375d7bd3015)
was located but not integrated or qualified. Windows has not been tested.

## Real initializer checkpoint

The isolated native runner now consumes the prepared image, enforces guest
read/write/execute regions, and calls the stock ELF's 26 dynamic initializers.
Its constructor-only test returned from all 26 and ran registered destructors.
The JNI diagnostic then returned from setFilesDir, setCacheDir, setAssetManager,
handleApplicationLaunch, setupNativeInterface and setupApplication. No game
machine code was patched. A registration that cannot be served stops with the
real guest PC and recent imports; it never returns fabricated success.

To reproduce on Fedora with the local Dynarmic development build, put the
original package in `PACKAGE` and give the diagnostic a fresh asset tree:

```sh
scratch=$(mktemp -d)
python3 swordfare/runner/stage-stock-assets.py "$PACKAGE" "$scratch/assets"
manifest=swordfare/preflight/Cargo.toml
cargo run --quiet --locked --manifest-path "$manifest" -- --write-runner-plan "$PACKAGE" |
  SDL_VIDEODRIVER=offscreen ALSOFT_DRIVERS=null bash swordfare/runner/test-init-local.sh --through-jni "$scratch/assets"
```

Use `--first-frame` only as a diagnostic: the path advanced into the stock
scene's numeric parser after real GLES and asset loading. A completed menu
frame, input, gameplay, save parity, Windows, and Waygate UI integration are
not established by these checks. The `--through-jni` and `--first-frame`
tests use new save and cache directories, never a Waygate or Neo save.
