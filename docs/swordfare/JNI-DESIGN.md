# Swordfare: Android JNI boundary

This adapter runs the fingerprinted ARM64 Swordigo build against specific
offline services. It is not a general JVM, NDK emulation layer, Android
launcher, or a security sandbox for arbitrary libraries.

## Modules and startup contract

| Layer | Owns | Does not own |
|---|---|---|
| `cpu/guest_machine` | AArch64 CPU, checked guest memory, virtual import traps | Java objects, Android services |
| `android/jni_table` | JNI 1.6 guest slot descriptors, receiver records, immutable publication, trap dispatch | Methods, Java-side state, references |
| `android/runtime` | Opaque reference registry, method descriptors, guest argument decoding, AssetManager | Guest image fingerprinting, SDL, OpenAL |
| Runner | Verified stock lifecycle entry points, host callbacks, thread and teardown order | Invented Java behavior, host pointers in guest tables |

Boot order: create and configure the guest thread; map its bounded writable JNI
scratch arena; construct Runtime and register host classes and services; publish
both JNI tables; relocate/map the stock guest; run image initializers and the
verified Native lifecycle. An installation failure aborts that bootstrap and
discards the GuestMachine. The table publisher does not attempt to roll back
previously bound traps within a partially failed installation.

On successful teardown, the runner finishes verified guest cleanup before
releasing the Runtime and its backing services. It must make no more guest
calls afterward. The Runtime and failure string are borrowed by the published
traps; keep both alive while the machine can dispatch. Guest object numbers,
JNI environment and VM receiver addresses, guest stack pointers, and guest
import PCs must never be converted to host data or function pointers.

## Guest ABI and dispatch

The [JNI function table](https://docs.oracle.com/en/java/javase/17/docs/specs/jni/functions.html)
provides JNIEnv slots 0–232 for the supported layout; the
[Invocation API](https://docs.oracle.com/en/java/javase/17/docs/specs/jni/invocation.html)
provides JavaVM slots 0–7. For the Android AArch64 guest, the first 64-bit word
at either receiver points to its own table; each entry is an 8-byte
little-endian guest gate address, not a C++ member pointer. The first four
JNIEnv entries and first three JavaVM entries remain zero. Known but unsupported
entries trap by name and index rather than returning a plausible value. The
receiver records and tables share a checked, read-only, non-executable page.
All gate ranges are disjoint within the guest import region.

The emulation thread that publishes the tables is the sole supported dispatch
thread. The host does not emulate Java thread attachment; JavaVM::GetEnv
returns the registered environment for supported versions, or `JNI_EVERSION`
for other versions. Attach, detach and destroy are unavailable. The ownership
check is diagnostic, not a promise that calling GuestMachine from multiple
host threads is safe.

[AAPCS64](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst)
uses x0 as receiver and x1–x7 for remaining register-carried integer-class
words. Supported integer/pointer/API-status results return in x0. Runtime's
descriptor decoder implements direct JNI scalar calls when arguments fit in
those lanes; the V form reads a checked guest AArch64 va_list; the A form checks
guest jvalue records. Runtime validates supported method families, staticness,
receiver and argument reference identities. FP return slots are not advertised
because they require a SIMD return register. Direct FP and spilled scalar
arguments are also unsupported; these calls stop explicitly rather than
returning a guessed value. Preserve distinctions:

- An engaged result containing zero is legitimate JNI null/false/void/success,
  depending on the method. An engaged negative JNI status is also meaningful.
- An unavailable slot, wrong receiver, out-of-bounds guest memory, or
  unregistered class/method fails the bridge call with table, slot and name.
  The runner should print the guest entry/PC/LR diagnostics, not host pointers.
- There is no Java exception-object engine; the existing ExceptionCheck
  reports false only for paths the Runtime continued successfully.

## Android source cross-checks

The local Android source snapshot includes ART and frameworks/base, not a
complete Android build. ART's `runtime/jni/jni_internal.cc` provides useful
reference behavior for handle storage, GetMethodID, ExceptionCheck and
the native function table; the NDK header and JNI specification remain
the guest slot ABI authority. Use framework Java sources only to check
the contract of a requested service. The runner does not embed ART or
copy Android framework implementations.

## Reference and resource limits

The current profile uses opaque, bounded reference aliases, explicit DeleteRef
calls, registered class/method identities, and bounded string copies in guest
memory. This is **not** full JNI reference semantics: local and global alias
types are not independently enforced, local frames and weak references are
absent, and some aliases and scratch-arena storage live until Runtime teardown.
Do not present byte-copy string APIs as complete Modified UTF-8/UTF-16 support.
If this grows into a general native mod host, implement typed local/global
lifetimes and local-frame cleanup before expanding the supported slot set.
Method IDs are not object references, and JavaVM/JNIEnv values are not asset
handles.

AssetManager uses a separate Runtime service; it shares neither JNI slot
numbering nor native pointers. No cloud storage, Google enrollment, network
provider or lifecycle support is inferred from an available JNI table. See
[Android/JNI host boundary](ANDROID-RUNTIME.md) for current Runtime support.

## Focused verification

`jni_table.test.cpp` drives real AArch64 `ldr; ldr; br` callers through the
GuestMachine and does not require game assets. It checks immutable publication,
fixed ABI indices, both receiver directions, legitimate zero/negative results,
wrong-receiver rejection, unsupported FP/attachment slots, and bad guest
addresses. From the project root with the existing Dynarmic checkout and libs:

```bash
set -e
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
d=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
l=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
c++ -std=c++17 -O2 -Wall -Wextra -Werror -I"$d/src" \
  swordfare/android/jni_table.test.cpp swordfare/android/jni_table.cpp \
  swordfare/android/runtime.cpp swordfare/cpu/guest_machine.cpp \
  "$l/libdynarmic.a" "$l/libZydis.a" "$l/libZycore.a" "$l/libmcl.a" "$l/libfmt.a" \
  -pthread -ldl -o "$temp/jni-table-test"
"$temp/jni-table-test" "$temp"
```

This focused test does not establish stock game/menu/gameplay reachability.
Use the separately documented runner smoke tests for those claims.
