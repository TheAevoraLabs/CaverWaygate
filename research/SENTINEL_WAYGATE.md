# SENTINEL — Waygate 0.3 release gates

Main f2b61fe integrates BUG-003, AEGIS and ECHO-01 source; preserve independent release version and migrate user configuration only as already supported. Waygate semantic version 0.3.0 / release build 6; platform absolute numbers must be allocated by build.rs and reported from exact artifacts. Linux Legacy requires the current sibling swordfare-runner; Windows is ReCaver only.

## Private installation vs updater

The historical signed desktop catalog intentionally accepts a launcher executable plus LICENSE notices, and both the current and earlier updater replace only that executable. The complete Linux manual distribution needs swordfare-runner too. The separate package_qualification.py helper produces complete **private/manual installation** ZIPs from explicit candidate inputs, with exact version, source, hashes, executable permissions and notices. Do not try feeding these full ZIPs into older automatic updaters or changing existing signed catalogs to point at them. No automatic 0.3 launcher publication is qualified until the supported update path preserves the companion environment (or an explicitly disclosed and tested migration path exists). A launcher-only automatic update can otherwise leave a stale/incompatible runner behind. Preserve installed binaries and profile/save/mod data.

ECHO-01 guest HUD is qualified for its documented developer plugin plan; the normal managed path intentionally removes developer plugin environment variables, and ECHO distribution integration (BUG-005) is not qualified. Do not ship a dev load bypass or advertise production ECHO GUI functionality. Leave the module outside the private normal launcher package until a production-managed guest module workflow has been separately qualified. Native Windows hardware testing remains pending.

## Qualification

- Build Linux and Windows MSVC using pinned Cargo graph, release build identity, stable distribution, preserving Linux default Legacy support and Windows --no-default-features.
- Compile runner against pinned Dynarmic sources/libs and verify real stock managed launch and clean shutdown, not a guest-engine reconstruction. Check ldd and stock build provenance, actual package extraction, file permissions and no game assets.
- Run cargo release tests, independent publisher and importer smoke tests, native RCSP Nightly/Light session smoke with isolated home. Verify protected AEGIS default, explicit/developer native policy, signed-engine trust, intentionally permissive manual launch, and exact identity persistence. Keep physical Windows GUI/native gameplay qualification distinct from cross-linking.
- Preserve prior artifact hashes. Keep all credentials/keys/admin tools and external debug files outside the archive. Public catalogs unchanged until applicable gates pass.
