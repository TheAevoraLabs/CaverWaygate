# Manual engine compatibility follow-up

## Failure evidence

The frozen Ironlake 4678 test archive contains ReCaver-light.exe and SDL3.dll.
Its existing IRONLAKE-QUALIFICATION.md reports successful registration and
launch through Waygate under Wine; the actual native tester's error is not yet
available. Do not identify the reported rejection as a hash allowlist without
that evidence. The prior release's register() in src/engines.rs never compared
manual executables to a catalog or approved hash list; instead it verified PE
or ELF architecture, hashed the selected executable and required a sibling
Windows SDL3.dll, then required a successful RCSP capability probe. A missing
optional build description already passed.

A separate reproduced defect: verified_engine_capabilities() refused any
changed or unrecorded executable identity before launch. The health/UI Play
path also classified unverified engines as a pre-launch failure. This was an
unnecessarily restrictive policy, not a demonstrated ABI failure.

## Correction

- src/engines.rs: capture selected identity, warn before running a changed
  or unrecorded installation, then recheck the exact snapshot before and
  after capability probing. External registration can use an executable that
  supplies SDL3 through its own valid runtime dependency search rather than
  requiring sibling layout. Actual probe failure remains a technical error.
- src/library.rs: request a session-only EngineWarning and wait for Continue or
  Cancel; closed/disconnected consent channel never starts an engine.
- src/ui.rs: dedicated modal for Continue Anyway / Cancel; escaping dismisses
  it without launch. Missing assets/files and stale registration still use
  recovery. Approval does not overwrite the recorded checksum or signed
  catalog identity.
- Capability detection accepts a single JSON protocol record among incidental
  startup diagnostic lines and reports subprocess exit code. It never invents
  missing RCSP/1 or explicit mod support, and rejects mismatched edition and
  incompatible machine architecture. A truly non-RCSP runtime can still run
  standalone, but is not claimed compatible with Waygate's integrated session
  protocol.

The frozen public packages remain unchanged. No catalog promotions.
Linux tests use a disposable fixture and verify actual child entry, explicit
mod handling, cancellation before child initialization, replacement approval,
and rejection if the file changes while awaiting approval. Existing update
and managed package integrity tests remain in the release suite. Native
Ironlake testing remains outstanding; the Wine toolchain used for yesterday's
qualification was temporary and is absent from the current environment.

## Current build evidence

- Frozen Ironlake archive checksum verified; exact executable SHA-256
  a48f515bcb52f41094f19c3561690c9c62273ab974ced1f0ce42689797e28bcf.
  Embedded capabilities template includes RCSP/1, explicitMods,
  nativeModPreflight and startupV1.
- `cargo test --release --locked --offline -- --test-threads=1` returned
  60 passed, 0 failed, 1 ignored after the changes. Existing native-preflight
  test now exercises a changed executable, consent, cancellation, a
  diagnostic banner, absent optional build metadata and a second replacement
  during consent. The fixture never uses the user's profiles.
- Linux `cargo build --release --locked --offline` passed, local absolute
  build 108. Windows cross-build attempted but current Fedora Rust 1.99.1
  has no MSVC target core/std. The previously used temporary toolchain is
  absent; the official target download endpoint could not be resolved.
  A new Windows package is not claimed.

## Final local evidence, Waygate 0.2.1

Version 0.2.1, release-build 5, local absolute 109. Full release suite
60 passed / 0 failed / 1 ignored. Linux release binary built with cached
dependencies. This is a local development candidate, not a published update.

The restored temporary Fedora Wine runtime was qualified after extracting
wine-core, wine-common and wine-filesystem (NLS data), with Wine graphics
DLL aliases from the matching RPM post-install manifest and a private
Xvfb display. Exact frozen Waygate 0.2 Windows and exact frozen
ReCaver Light 4678 tested successfully:

- Engine `--capabilities-json` exited zero, reported Light, RCSP/1,
  explicitMods and nativeModPreflight true, exact build 4678.
- Waygate `register-engine` exited zero and recorded external=true,
  exact executable SHA-256 and companion DLL SHA-256, selected Light.
- Waygate `register-assets` and `smoke` exited zero. Observed
  hello, Renderer: OpenGL 1 (Legacy), pong, stopped. Engine acquired
  Mesa llvmpipe OpenGL 2.1 / GLSL 1.20 and reached first-frame.
- Therefore the native tester's initial rejection is not reproduced
  on this exact pair. The tester's error and hardware evidence are
  still required; no native Ironlake qualification is claimed.

Actual GPUI 0.2.1 Linux via isolated Xvfb: registered a private copy of
the real Light 4668 executable and appended harmless bytes after
registration. Play displayed Manual engine compatibility. Cancel
returned to Home without engine.log. Repeated Play and Continue Anyway
reached real stock Swordigo title and RCSP connected. Stop game
returned to Home with Game closed. The persisted SHA-256 remained
the original identity and differed from the modified file, demonstrating
session-only consent. No real profiles/saves were touched.
Screenshots and test logs exist in temporary storage; no public
release or catalog modifications.

## First-time Windows GUI follow-up (2026-12-22)

Initial public 0.2 picker/drop handler set an executable path without a
registration record; Settings registration was a different path. Unified
manual import and registration now agrees with Play, Verify and Bind/Use.
Wine fresh install with independent APKM (937 files) and original Nightly
passed actual GUI Play, Verify, alternate Light registration, switch back
and restart persistence. Exact test package 119 also imported Ironlake
4678, ran the OpenGL 2.1 smoke path, and displayed correct probe metadata.
Empty recognized-assets splits preserve prior data; partial imports warn
without rejection and unattended smoke terminates if consent is needed.
Recovery popup no longer clips its third card in normal or compact initial
window. Final build 121 additionally enables resize; the final Linux build
120 and 61 passing release tests (1 ignored) passed. Native hardware,
literal OS drag/drop, and high-DPI rendering are distinct qualifications.

Exact build 121 package Wine 144 DPI / 1280x800 recovery screenshot and
scroll passed: real missing executable, all cards readable, accurate message
and every action accessible. Home toolbar Import Folder clips at the far
right at this effective viewport, a separate pending responsive-layout
defect. No native Windows DPI qualification is claimed.
