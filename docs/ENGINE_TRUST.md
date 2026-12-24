# Engine identity and trust (BUG-003)

Waygate and ReCaver are independently released. Two decisions are separate:

1. Authenticity: is the exact executable and its loadable sibling libraries
   authenticated by Aevora or explicitly trusted by the user?
2. Compatibility: after authentication or consent, does RCSP/1 with explicit
   mods actually work? Native mod preflight and structured startup are
   optional features, not strict engine-version pairings.

## Official detached identity

Release tooling generates an adjacent file named
ReCaver-nightly.aevora-engine (Linux) or
ReCaver-nightly.exe.aevora-engine (Windows). Light uses its own name.
The envelope uses the same two-line base64 payload/signature and RSA
PKCS#1 SHA-256 channel roots as the existing desktop updater. The signed
payload schema, Aevora-Engine/1, identifies product recaver, stable/beta
channel, Nightly/Light edition, OS, architecture, numeric absolute build,
release-series build, exact build description, RCSP and capability
booleans, executable SHA-256, and companion filename/digest map. Windows
requires SDL3.dll; unexpected sibling DLLs or Linux shared objects change
the identity. System libraries and explicitly chosen mods are not part of
this release identity.

Only existing public channel verification keys are built into Waygate.
No private key, signing endpoint or dynamic trust-root download is used.
Both signature and file hashes must match before executing the probe.
The probe must agree with authenticated builds, edition and known
capability fields, including the optional `aegisPolicyV1` (absent defaults false).
An engine signature authenticates the binary; it grants no developer privilege.
See [AEGIS policy integration](AEGIS_SECURITY.md). Automatic trust starts at the qualified 1.1 absolute
build 4670, not an exact release version. RCSP/1 and explicit mods are
required for integration; optional capabilities can degrade. An unrecognized
protocol/edition remains eligible for an explicitly chosen standalone launch.

A compatible signed update can replace the registered file even when its
old recorded hash differs. Offline verification is repeated before launch;
the ordinary health monitor remains lightweight. This is not an OS sandbox
against processes running as the same user: a hostile local process could
race path/byte replacement. Waygate rechecks identity before and after
probing, and immediately before launching. Do not grant trust in writable
attacker-controlled folders.

## Manual engine workflow

Registering/dropping a file binds it without running it. For an unknown
name, Nightly/Light is inferred from the name or selected profile; choose
the intended slot first. Verify installation does not execute unapproved
code. Play shows a trust decision for unknown, modified, or invalidly signed
files. Continue Anyway is one session. Trust exact copy persists explicit
local approval scoped to canonical path, platform, edition, executable
bytes and all relevant sibling library hashes. Subsequent changes need a new
decision. Manual approval is displayed as manual, never signed.

CLI users can explicitly opt in:

    waygate register-engine /path/to/ReCaver-nightly --trust-exact
    waygate trust-engine --trust-exact    # currently selected engine only
    waygate verify-engine                # reports official vs manually trusted

Only use these commands for executables you have personally authorized.
To clear saved manual decisions, close Waygate and remove only its
engine-trust-v1 directory inside the Waygate library. It does not remove
profiles, saves, assets, engines or official trust. Incompatible engines
may still open standalone with separate one-session consent.

## Already-published releases

Do not modify immutable distribution ZIPs. Published 1.3 Linux stable
feeds are already signed: catalog build 35 is the release-series counter,
while absolute executable builds are Nightly 4754 and Light 4757. For
a legacy authenticated package, put the existing signed catalog envelope
and its exact original signed-feed ZIP next to the executable using
<executable>.aevora-catalog and <executable>.aevora-package.zip.
Verify the archive hash, strict member names and installed member digests
offline; only then execute its older capability probe to discover absolute
build/capabilities. Catalog expiry is an update-feed freshness control,
not a historical artifact authenticity deadline. A withdrawn envelope
cannot be a proof; offline verification cannot learn a later withdrawal
or key revocation. New managed updates retain this proof automatically
if their old package lacks a detached identity. No network lookup on Play.

The manually distributed Windows ZIPs lack signed desktop feeds.
Authenticate via detached sidecars backfilled by the secure release
operator against the unchanged published archive checksum and qualified
matching capability receipt, then distribute separately when authorized.
Until then, exactly approved manual trust is correct; do not make an
unsigned checksum or self-reported build official.

## Release operator workflow (not publication authorization)

In the CaverEngine release workspace use
tools/relaunch_update/engine_identity.py on a qualified exact release ZIP
or canonical loose executable. Supply the independently recorded artifact
SHA-256, exact engine's qualified --capabilities-json record, channel, OS,
architecture, edition and absolute build, and offline channel key. For
loose Windows executable supply independently recorded SDL3.dll hash;
a ZIP digest already binds the companion. Output is create-only, verified
against matching public key, and does not change the input. Example
(placeholders):

    python3 tools/relaunch_update/engine_identity.py --artifact PATH/qualified-immutable.zip --artifact-sha256 RECEIPT_SHA256 --capabilities PATH/exact-capability-receipt.json --channel stable --platform windows --edition nightly --build ABSOLUTE_BUILD --key SECURE_OFFLINE_PATH --output ReCaver-nightly.exe.aevora-engine

For future packages include the detached sidecar with executable/companions
and notices in the existing desktop_release.py package command. New ReCaver
packages require and verify the sidecar; historical package inspection
remains supported. The signed desktop catalog still uses the established
release-series build counter, while engine manifest carries both counters.
No release/catalog is promoted by the identity tool and no version locking
is introduced.
