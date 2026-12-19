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

## Menu and original saved-game qualification

The exact APKM staged 928 resource files and nine music tracks. The test
verified the animated original menu, drove Start into the real Saved Games
screen through the original AArch64 JNI signature, created a disposable
`.gplayer`, re-opened the same profile in a fresh process, and rendered
the original first scene. The original quit call and registered native
destructors returned successfully in the 420-frame saved-game run. A
120-frame C ABI smoke separately drove the actual stock engine and counted
120 successful presentations. These captures remain private.

Desktop cloud and store status is explicitly offline: no snapshots fetched,
zero restored purchase entitlements, no ads or analytics backend. No stock
ELF bytes, game assets or real user profiles are shipped. Do not interpret
the visual/save results as a full campaign, native Windows or Kiwi qualification.

## Vanilla gameplay qualification on Fedora

- Fresh original run: 4,070 stock frames, including the full dream, both
  dialogue dismissals, walking and a rendered jump in Hiro's house. The
  actual save recorded `movieplayed`; normal quit and destructors finished.
  Peak RSS was 215,360 KiB for this timed runner. This is a single-session
  measurement, not a comprehensive memory-leak guarantee.
- Independent town fixture: an isolated copy loaded into Cairnwood Village.
  Native touch input moved Hiro away from the entrance. Touching the other
  fixture's door loaded `town_herohouse` and saved `spawn_from_town_part1`;
  both 500-frame runs quit without guest errors.
- Waygate Linux Debug and Release spawned the real ARM64 sidecar and took
  the stock menu through 120 presentations on the C ABI with private state.
  The default selected ReCaver was unchanged after repeated Swordfare
  registration. Native Windows remains unqualified.

A separate isolated Plains checkpoint produced a visible stock sword attack
and a magic projectile through JNI touch input. Both runs completed 427
frames and invoked original shutdown. Debug and Release Waygate also
exercised the registered Swordfare profile's launch route, with an actual
120-frame C ABI sidecar run in each profile and the default ReCaver
selection unchanged. The native Waygate UI clicking was not part of that isolated
registration test.

A further fresh runner reloaded the saved house state, walked through the
exit, and wrote `town_part1` with `spawn_from_town_herohouse`, completing
the round trip. The out-of-process Stop marker was tested with an active
offscreen `--play` session: it reached original quit, wrote options, and
completed the registered destructors without a forced process kill.

## Waygate Legacy engine profile

In the local Linux development build, open any instance and select **Legacy**
in the engine picker (also under **Settings → Engine**). Legacy uses exactly
the resources selected in Waygate, with music from the existing asset layout.
A normal APK/split import extracts game assets once and retains a verified
stock ARM64 `libswordigo.so` when present. The original archive is not retained
or needed for sessions. For an existing resource-only import, **Add engine
library** (or `waygate register-legacy STOCK_ENGINE.so`) registers only the
original Swordigo 1.4.13 build 49 library. This does not re-import the game.
Earlier APK-backed Legacy registrations are migrated when still available.
Neither the stock binary nor Android assets are distributed with Waygate.

Nightly stays the default. Engine choice and Legacy window preset are
independent instance preferences. Every normal Legacy launch requires an
explicit confirmation of the save-risk dialog; **Back up saves** makes
a backup without starting the game. Legacy uses the same `saves/` as
ReCaver in that instance. The native guest maps just its Android Documents
directory onto that folder; runtime cache and Android state remain apart.
Early developer sessions' standalone saves are not merged automatically.
No ReCaver or Kiwi mods are loaded by this Waygate Legacy path.

Waygate captures Legacy output in the instance log, reports readiness via
RCSP/1, and requests a graceful stop. The console
`waygate smoke-swordfare-profile` runs with disposable saves and leaves the
instance’s selected engine unchanged. Windows Legacy, full interactive RCSP
command parity, remapping and SRE guest input/telemetry are not implemented.

### Standalone boundaries

The integrated backend takes the current Waygate resources path, the verified
guest library, and the current instance settings. The Android AssetManager
maps its `resources/` prefix onto the existing read-only directory; the music
player uses the existing sibling `music/`. No synthetic APK, hardlink tree,
or second asset tree is needed. The per-instance runtime subdirectory is only
for Android host-emulation state and cache, not another selectable instance.
It shares the regular instance lock, backup flow, save directory and log.
The older direct CLI and stock-package helpers remain developer tools;
Waygate's engine picker never passes a package to the Legacy loader.
