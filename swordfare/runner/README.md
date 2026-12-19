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

## Explicit Waygate process launch

This is an opt-in CLI route, not a replacement for Waygate’s ReCaver backend.
Build the normal Waygate binary and place these two developer sidecars beside
it (use a disposable output directory for evaluation):

- `swordfare-preflight`: build with `cargo build --locked --manifest-path swordfare/preflight/Cargo.toml`.
- `swordfare-runner`: build with `bash swordfare/runner/build-local.sh /path/to/swordfare-runner`.

Then use `waygate --swordfare PACKAGE ASSETS_ROOT STATE_DIR`. The launcher
starts the Rust preflight and the native runner as separate processes and
connects them with a streamed, bounded plan. It does not pass a host library
handle or a C pointer across processes. It requires a new state directory or
one already marked as a Swordfare profile. The ReCaver library/profiles and
ordinary Waygate initialization are not entered by this route.

Private automated mode `--swordfare-smoke` uses the same process launch and
runs 120 fixed steps through the real C session API. Set the offscreen/dummy
driver environment variables above. On Linux it requires an available
Mesa-compatible OpenGL ES 1.x context; lack of such a context is an actionable
startup error, not a renderer fallback. No native Windows build or gameplay
has been qualified yet.

For the Waygate profile UI, use `waygate register-swordfare PACKAGE ASSETS_ROOT`.
This adds or refreshes a distinct Swordfare card without selecting it or
affecting existing ReCaver profiles. Select that card and press Play;
the launcher passes a separate `profile-N/swordfare` state directory to
the runner. Stop requests go to the child and ask it to use the stock
shutdown path. The GUI route does not accept or start native mods yet.

For a direct terminal launch that survives development-build cleanup, run
`bash swordfare/runner/play-local.sh PACKAGE [PROFILE_NAME]` from the repo.
The runner and staged original assets are temporary; only the dedicated
developer save under the current user's XDG data directory persists.
