# Local stock Swordfare runner

Prerequisites: Linux x86-64, C++17, SDL3 3.2+, EGL/GLES1 Mesa, OpenAL
Soft, mpg123, zlib, Cargo, and the Dynarmic developer build described in the
[bootstrap record](../../docs/swordfare/BOOTSTRAP.md).

The launcher and production catalogs are not used by this test. No
proprietary files or captured frames are part of the repository.

- `--through-jni`: runs constructors and native setup with the actual stock ELF.
- `--menu-smoke`: runs 120 fixed-delta update/draw frames and the original quit
  path. Set `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null`
  for an isolated test.
- `--play`: opt-in SDL window. Mouse maps to original touch JNI, Escape to the
  original back action. This development entry point is not Waygate
  integration and is not the default ReCaver path.

The command accepts the private staged asset root and uses a fresh test state
by default. To reuse disposable profile state between test runs, make an empty
private directory with `mktemp -d`, place an empty
`.swordfare-test-state` file there, and set `SWORDF_SMOKE_STATE` to its path.
Do not point it at existing game profiles. Test-only trace and frame-capture
controls are confined to the diagnostic runner.
