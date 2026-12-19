# Swordfare SRE SDK starter

Development-only, stock Swordigo 1.4.13 build 49 Android ARM64. Build from
repository root with `bash swordfare/sre-sdk/build.sh /tmp/libsre_starter.so`.
Default inputs are the local ReCaver SDK a5ae8a9, Android NDK r27d (API 24),
and the original stock ELF. The build pins its SHA-256, links against it
without bundling it, and asserts the starter's two imports and single export.
No Android C++ runtime is needed by this starter.

## Exact ABI boundary

| Declaration | Stock dynamic export and IDA indexed address | Evidence/decision |
|---|---|---|
| `float Caver::Vector2::Angle() const` | `_ZNK5Caver7Vector25AngleEv` at `0x539bb4` | Stock reads x/y at offsets 0/4 via this and returns float via AAPCS64 s0. IDA shows atan2f, a near-zero guard, and wrapping negative angles. |
| `Vector2(float,float)` | Inline SDK definition in this mod | Only creates the two-float value; no host pointer, ownership, vtable, or by-value aggregate crosses the boundary. |

Evidence: `reference/ida-arm64/index.tsv` and
`functions/Caver/Vector2/0000000000539BB4__Angle.c`; compare with
`llvm-nm -D` on the pinned ELF. Name matches alone do not verify return
types or class layout. This does not bless the rest of the Vector2 header:
for example, the SDK's declared Distance and IsClose were not exported
from this stock dynamic table, and aggregate-return methods were not audited.

No SDK-wide compatibility is implied. ReCaver-only events, native hooks,
GUI/entity layouts, C++ standard library objects, ownership or allocator
crossing, and ARMv7 are outside this starter. The demo only computes a
stock angle; `0x535245` is an optional guest smoke check, not a loader API
return contract. An ARM64 link does not establish guest runtime support:
the host preview must resolve the explicitly linked stock JUMP_SLOT.

## Typed lifecycle extension

`sre-sdk/sre_v1.h` is a C11/C++ header for
`swordfare_sre_subscribe_v1(event, callback)`. This versioned SDK
import is resolved by the Swordfare guest loader, not by
Android or the stock library. Register one before-update and one
after-update callback per module during that module's initialization.
Callbacks receive a float frame delta and run in dependency order,
with an instruction budget. The loader verifies each callback is
aligned and lies in that module's executable guest range; a duplicate,
foreign address, unsupported event or late registration is rejected.
These callbacks are available only through the explicitly selected
developer package session, not the stock or ReCaver default path.

The r27d/API 24 ARM64 tests verified callback ordering, float arguments,
invalid and duplicate registrations, and exactly 240 opted-in callbacks
across 120 stock frames. A C11 header syntax test and ownership regression
test are also available. This is not a GlossHook or arbitrary address hook.
