# ReCaver 1.2 and Waygate 0.2.1: final release qualification

**Status: HOLD publication and all update-channel promotions.** This is readiness
preparation, not an authorization to publish. The two release lifecycles are
independent. Existing 1.1/0.2 and dedicated Ironlake test artifacts remain
immutable. Stable Waygate 0.2.1 is conditional on native qualification; its
test artifact 121 must not be silently replaced during the owner's examination.

## Frozen Waygate test artifacts

| Platform | version / absolute build | SHA-256 | State |
|---|---|---|---|
| Windows x86-64 | 0.2.1 / 121 | `8ea946d359b7cc16622ac19e5b1e2c2bfc8d5f633082ba2357af9e14418dc07c` | private exact ZIP, awaiting native Windows |
| Linux x86-64 | 0.2.1 / 120 | `fbfb061485e148ff7d68c500f8e8f781a6a6c4b312bf756be834ec382f022690` | private exact qualification ZIP, local smoke PASS |

Both are local distribution builds, with licenses and exact corresponding
source patch against Waygate main b377043dcc16a9c2477560ed453798c9371daa55.
The Windows ZIP is byte identical to the file already delivered. No rebuild
of these candidates; the Linux binary is the existing release build, newly
packaged and byte-matched. ZIP integrity and SHA-256 verification passed.
All seven frozen 1.1/0.2 package checksums passed again on December 22.

- [x] Final Release suite: 61 passed, zero failed, one ignored live-catalog test.
- [x] Exact packaged Linux Waygate 120 ran both exact published 1.1 Nightly
  4667 (Vulkan) and Light 4668 (OpenGL 1 Legacy) under isolated Xvfb software
  rendering; trusted Lua mod discovery, hello/pong/stopped and isolated
  profile data/saves/cache passed.
- [x] Same launcher ran two different release numbers: official 1.1 Nightly
  and ReCaver 1.2 Light development prototype 4686; both completed actual
  RCSP sessions with correct renderer and clean shutdown. This proves this
  pairing, not full future compatibility or a full-source engine build.
- [x] Unrecognized manual engine fixture can intentionally launch standalone;
  no version equality gate. Managed RCSP uses reported protocol/explicitMods
  and optional flags, not matching release versions.
- [x] Windows build 119 prior ordinary-user Wine install and Play, Verify,
  switch, restart; final 121 package 150% DPI dialog and scroll exercised.
- [ ] Owner's native Windows 121 workflow below.
- [ ] Production native Linux GUI smoke of exact publication artifact,
  if packaging metadata changes. Re-run tests on any new executable bytes.
- [ ] Read-only signed live catalog and representative existing mod/package
  check before publication; ignored live-catalog test is not a pass.
- [ ] Document/triage the remaining compact Home toolbar clipping and
  already-scrolled-dialog shrink/footer edge case (about 20px). If they
  block native workflow/accessibility, fix and issue a distinct test build.
  Otherwise defer to maintenance. Never mark them as qualified.

## Native Windows 121 owner checklist (use disposable profiles)

1. Extract the provided exact ZIP; record OS/GPU and build 121.
2. Fresh account/state: import independently obtained APK/APKM/XAPK or a
   manual assets folder. A partial recognized import must warn but not
   reject; an empty split must preserve existing assets.
3. Drag/drop official 1.1 Nightly/Light executables from extracted packages,
   with companion SDL3.dll in place. Press Play without special Bind
   workaround. Verify should identify the actual engine. Register/select
   a different engine via Settings, switch back and restart; verify persistence.
4. Run ordinary Play and real scene transition, movement, audio, save/reload,
   clean shutdown. Test one trusted compatible mod. Ensure no stray console.
5. Rename a disposable resource or engine file while open; recovery should
   remain responsive and accurately report the problem. Restore and launch
   only when Play is explicitly pressed. Verify that unrelated state survives.
6. Test 100% / 150% DPI (if available), the recovery cards, scrolling and
   resize/Close buttons, noting the two documented layout edge cases.
7. A manually selected unfamiliar engine may warn and use standalone mode;
   do not expect launcher-managed profiles or native mod preflight where the
   integration is absent. Do not execute unknown/untrusted binaries solely
   to test this; use a trusted fixture.
8. Directly start a known compatible ReCaver without Waygate. Keep standalone
   assets/mods/saves independent. Report pass/fail, build, renderer and exact
   privacy-redacted error if any. No need to test Ironlake to qualify ordinary
   Windows support; Ironlake 4678 remains separately gated on its target GPU.

## Independent ReCaver release gate

ReCaver 1.2 full-source release builds, SDK ABI review, and native platform
qualification are separate work. Its local incremental engine prototypes
are not frozen full-source release candidates. Waygate can be released
independently after its own qualification; future ReCaver versions should
target the stable launcher interface wherever practical. The launcher must
not be an engine version gate. Keep maintenance and genuine security or
correctness fixes; prioritize ReCaver and Waygate Connect development after
the stable baseline is qualified.

The exact packaged Linux regression rerun also passed the synthetic archive
matrix and ten manual-install reconciliation checks. Valid containers with
no recognized payload are harmless no-ops; unsafe paths and malformed outer
archives remain errors. No package or renderer behavior was changed by these
test-fixture corrections.
