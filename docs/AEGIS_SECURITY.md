# PROJECT AEGIS — Waygate SECURITY-01 integration

Local development only. This is an additive ReCaver 1.4 policy request interface,
not a Waygate release, a launcher requirement for ReCaver, or a native security
authority. ECHO (Swordfare) is independent and unchanged.

## User workflow

In a ReCaver profile's **Engine & display** section, select:

- **Protected** (default): request ordinary protected gameplay.
- **Diagnostics**: request the Explicit native profile. The modern/original
  read-only HUD and rendering statistics can be enabled; collision and
  world-only views are independent, opt-in choices.
- **Developer**: paste a signed developer credential, then deliberately request
  Developer Mode. The launcher only reports credential presence before launch.
  It cannot grant Developer authorization. The native engine authenticates it
  independently and applies any stricter mod/world/session requirements. A
  loopback terminal listener is a separate opt-in, not automatic.

Paste reads one text clipboard entry only after the user's button action. The
credential is never displayed or included in library metadata, launch arguments,
environment variables or launcher logs. Do not paste the issuer's private key.
The native engine expects the exact issued credential text; do not normalize,
trim or rewrite it. Clear clipboard history if necessary. Invalid/expired/
wrong-scope credentials remain denied by the engine; a launcher presence label
is not authentication.

Remove credential revokes the stored local assertion and selects Protected for
the next launch. Stop the game before replacing/removing authorization. A
restricted session cannot elevate in place. Developer mode is not automatically
activated by pasting. The launcher neither issues nor signs credentials.

Old profile fields such as `enable_cheats=true` or `debug_tools=true` are ignored
as authorization (they do not migrate to Explicit or Developer). New profiles
and profile copies/restores start Protected. A legacy timing trace preference
remains a separate explicit performance option; for AEGIS-capable engines the
launcher sends that preference only when rendering diagnostics are requested,
and the native policy remains authoritative. No changes to normal performance
target, mod imports, game rendering, saves, updates or launcher independent
release lifecycle.

For engines without the optional AEGIS capability, Waygate retains RCSP or
standalone compatibility, passes no new policy flags, and reports AEGIS
unavailable (or unconfirmed if not using RCSP). The old `--no-console` option
is only best-effort compatibility; it is not enforcement. A user can continue
to use their explicitly approved older engine and native mods. Do not claim
Protected/fair-play for unsupported engines. Legacy/Swordfare is not
ReCaver's native policy system.

## Native credential transport and storage

Aegis uses the existing profile `--data-dir`, not argv/env credential transport.
The opaque signed bearer assertion is placed in
`profile-N/data/aegis-authorization` by explicit user action. It is bounded to
16,384 UTF-8 bytes and never parsed for claimed authority by Waygate. Native
verification validates the signature, product, build, expiration, capabilities
and optional instance binding. The issuer can provision a matching
`aegis-instance-id` in the same restricted instance directory for an
instance-scoped credential; this launcher does not issue or create binding IDs.

Linux restricted-storage fallback: require real, non-link profile/data
directories, create a new temporary file with mode 0600 and O_NOFOLLOW,
write/sync, atomically rename and sync the parent. Existing insecure/symlink
credential files are not called present; replacing a safe regular file does
not write through it. Remove does not follow a link target. The profile running
lock prevents Waygate credential changes while its game runs. No backup/clone
copies the profile data credential. A deliberately archived/deleted profile
directory remains an owner-controlled archive (not a live profile); revoke
before archival if retention of the bearer assertion is not desired.

Windows implementation creates the file with a protected DACL granting
OWNER RIGHTS and SYSTEM full access before writing its first byte. The
regular-file/reparse-point checks and same-directory atomic replacement are
preserved. This Windows path is pending native qualification: validate the
resulting ACL for a standard local user, overwrite/remove, Unicode paths and
a foreign account before recommending distribution.

The assertion is signed bearer material, not a raw signing/private key.
Restricted file storage does not make an arbitrary same-account process or an
in-process native plugin trustworthy. Anyone given arbitrary code execution
with access to the profile data might read the assertion; explicitly trusted
manual engines must be code the user trusts. Local deletion is not issuer
revocation; an exported/captured assertion remains governed by the signed scope
and expiration. Network services, competitive-server authority, and native
policy enforcement are implemented and validated separately by ReCaver.

The UI gets metadata-only credential presence in its existing background
health-monitor pass. Credential writes and removal run off the GUI thread.
No additional background polling thread or per-frame credential verification
has been added.

## Negotiation

First authenticate the signed executable/companions or obtain the existing
explicit manual trust decision. **Then** run `--capabilities-json`, preserving
BUG-003's probe-order guarantee. The optional `aegisPolicyV1: true` field is
only accepted in the negotiated capabilities record. A signed new engine
identity must bind that capability; its authenticated metadata must match the
probe, and an absent field on older signed manifests defaults false.

For this capability, pass:

```
--aegis-policy protected|explicit|developer
--aegis-diagnostics DECIMAL_MASK
--aegis-terminal-listen        # Developer request only, explicit opt-in
```

Explicit V1 mask: Modern F3=(1<<0), Original HUD=(1<<1), RenderingStats=(1<<2),
Collision=(1<<3), WorldOnly=(1<<4). Other bits are not launcher diagnostics.
Protected and Developer requests pass a zero diagnostic-selection mask; the
native Developer grant is constrained by its signed credential. The engine
still independently verifies everything. Smoke tests always request Protected,
never a persisted Developer/Explicit request.

The supporting engine emits a native status event after applicable initial
restrictions and before ready, optionally followed by monotonic restrictive
updates:

```
RCSP/1 aegis-policy-v1 {"authorized":"protected","effective":"protected","capabilities":0}
```

Only a negotiated V1 engine may report this event. The launcher bounds and
parses the payload, checks authorized/effective profile and known masks, checks
that reported authorization does not exceed requested profile and that later
updates cannot restore privileges, and displays the interpreted state while
the process runs. Missing or invalid status is unconfirmed, not success.
Unrecognized engines cannot claim an AEGIS state by emitting an unsolicited
event. No raw security event payload is written to launcher status/log.
These reports remain descriptions of the engine process; they do not prove a
client's integrity to a multiplayer authority.

## Local qualification (2026-12-24)

Base: BUG-003 Waygate `2e356b7`. Separate local
`dev/waygate-aegis` worktree; no changes to ECHO, installed launcher,
live libraries, prior packages, release counters, catalogs or remotes.

Linux release-configuration source compiled and linked with the existing
Cargo release dependency artifacts in read-only reuse (Rust 1.99.1,
thin-LTO, opt-level=s, codegen-units=16). The isolated binary reports
Waygate 0.2.1/local/absolute=0 (unreserved verification only). Exact files:

- `/tmp/waygate-aegis-evidence/waygate` SHA-256
  `4aa11aced5b01b3b889bd76c2d450a3fb813e945e5ebfbf0c25efc1ce84aa104`.
- `/tmp/waygate-aegis-evidence/aegis-tests` SHA-256
  `568567fe9168fbaed65df2655704a47685b071080263de7d6287a0a1a74a1d3e`.
- Qualification logs in that directory; `compile.py` derives the exact
  direct dependencies from the existing Cargo fingerprint rather than creating
  another multi-gigabyte build cache.

All 70 offline Rust tests passed, 1 live-catalog test ignored. Dedicated
tests check fail-closed old settings, masks, old/new negotiated process
fixtures, impossible/unsolicited/escalating status, no credential in argv/env/
JSON/logs, credential write/replace/remove and Unix permissions, symlink
redirection, running lock, normal backup and duplicate isolation. Existing
engine trust and startup/registration/import/update/Legacy tests passed.
Mock engine statuses test launcher transport and presentation semantics,
not the native engine's cryptographic authorization.

Actual Waygate-managed Protected smoke tests on the exact native candidates:

| Engine | SHA-256 | Real renderer | RCSP | Native status |
|---|---|---|---|---|
| NEXUS+AEGIS Nightly | `9afa5eb139c58e5612fba96daa751aae1f5c9740a84d07a5c7d121ee6f1f0c2e` | Vulkan | hello/pong/stopped | Protected effective/authorized |
| NEXUS+AEGIS Light | `81964d31f172d45df9f1bd58ba0fabf3d2d0623ae69e2b2e49a3726d3dbb0d50` | ES1 | hello/pong/stopped | Protected effective/authorized |

Both use independently registered/explicitly trusted exact copies and disposable
Waygate profiles. No real credential was used or copied and no existing user
profile was launched. Engine build labels remain cached 1.3 metadata in the
replacement-object verification binaries; exact hashes identify these tests.

Actual manual UI screen review remains open. A local headless GNOME/Wayland
test compositor and Waygate process started with an isolated library, but
its AT-SPI registry could not activate and the screenshot D-Bus call was
access-denied. No successful GUI interaction or visual layout qualification
is claimed. Native Windows Rust target standard library/dependency graph and
Wine are unavailable; Windows compilation/runtime/ACL qualification remain
pending. Native engine authorization matrix and physical Android qualification
are separate evidence in CaverEngine. No release, packaging, update promotion
or remote push is authorized or performed.
