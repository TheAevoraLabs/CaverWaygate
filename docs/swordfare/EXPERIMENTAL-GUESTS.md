# Experimental Android ARM64 guests on Linux

Normal Waygate Legacy, stock registration and the stock symbol database still
require the unmodified Swordigo 1.4.13 build 49 binary. To explicitly try a
local alternate shared object, use a separate profile:

```sh
waygate --swordfare-experimental-smoke /path/to/librecaver.so /path/to/staged-assets /path/to/new-experimental-profile
```

The assets argument is a directory containing `resources/menu.scene`. The
profile path must be new or an existing profile marked for experimental
sessions. Use `--swordfare-experimental` for an interactive attempt.
Only run guest libraries you trust. This is a compatibility harness, not a
security sandbox.

Preflight validates the ELF and warns with the selected file's SHA-256.
The experimental plan is generated from that ELF's own load segments,
relocations and dynamic exports. It cannot be consumed in normal mode, and
the experimental runner will not accept a stock plan, shared instance
settings/saves or plugins. It does not attach stock layouts, desktop HUD
patches, death-screen recovery, or the stock hook index. The existing JNI
and host services are used, with missing required imports reported normally.

## Android guest services and current boot boundary

The headless MediaNDK bridge exposes the six real format-key data symbols
and explicitly returns unsupported, null or a failure sentinel for media
operations. It does not instantiate a decoder. Guest C++ TLS destructors
execute LIFO on the owning thread before its pthread-key destructors; main
TLS runs before process-wide exit handlers. Native modules remain loaded
for the life of the guest. A synthetic NDK fixture under
`swordfare/android/tests/` checks worker and main cleanup, media failures and
kernel-backed getrandom, including invalid pointer and flags handling.

The JNI bridge provides the real nullable `Native.mainActivity` field for
the SDL host (no Android Activity exists). It also supports the existing
typed static device fields and accepts ExceptionClear with no pending
exception. Unsupported JNI calls remain diagnosed, not reported as success.

Fedora test: the stock library runs 120 frames. The test `librecaver.so`
(build ID `958af21f8c578bdf08c9a687a4a94ff698e6b918`) resolves all seven
previously missing symbols, completes 77 ELF initializers and native JNI
setup, uses guest anonymous read/write `mmap` during application setup, and then
reads the isolated guest environment, prints its build banner and reaches
viewport setup. The guest condition implementation lets it load the menu
and present all 120 frames. The remaining known failure in this smoke path
is a mutex error during native teardown, not boot or drawing. A separate
interactive test reached hero spawn and then the runner exited without a
guest fault in the log; stable gameplay is not verified.
See [guest conditions](GUEST-CONDITIONS.md) for the test details.
See [guest memory](GUEST-MEMORY.md) for the mapping contract and evidence.
This is not a ReCaver boot qualification and does not change stock
verification.

To build the fixture with Android NDK r27d from the project root:

```sh
aarch64-linux-android24-clang -O2 -fPIC -shared \
  swordfare/android/tests/guest_services_fixture.c -lmediandk -llog -lGLESv1_CM -o /tmp/guest-services.so
waygate --swordfare-experimental-smoke /tmp/guest-services.so /path/to/staged-assets /tmp/new-guest-services-profile
```

Expected output includes `CONDITION_VARIABLES_OK`, `MEDIA_AND_TLS_OK` and
120 frames from the fixture.


Guest `getenv` exposes only `LANG=C.UTF-8` and `TMPDIR` pointing at the
sandboxed Android app cache. Values live in read-only guest memory.
It returns null for unset names, including host debug variables and
secrets. ReCaver's first lookup is `CAVER_MOD_TRACE`; it is intentionally
unset. A host-sentinel test checks that no host variables leak.


Optional Android crash-handler registration receives ENOSYS. Signal masks
support real empty/fill operations; there is no guest signal delivery and
no forwarding of guest signals into the host. Swordfare's own fault
reporting remains active. Socket creation in the offline guest returns
EAFNOSUPPORT, so ReCaver's optional terminal server cannot bind a host port.
The experimental first viewport has a finite 1.6-billion-tick budget for
loading high-DPI fonts and textures. Experimental later resize and touch
callbacks have a 400-million-tick budget for scene transitions; ordinary
Legacy budgets are unchanged. The live test used a 640×360 logical window
with the native GLES 1.1 context on Fedora Wayland.
