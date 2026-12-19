# Android/JNI host boundary

This is a standalone C++17 compatibility layer for the ARM64 guest, not an Android runtime, game patch, or claim of boot progress. The recorded vanilla launch goes through setFilesDir, setCacheDir, setAssetManager/resources, handleApplicationLaunch, initMusicPlayer, setupNativeInterface, setupApplication and setApplicationViewSize. The recorded bridge resolves Native and the game-facing MusicPlayer operations (loadFile/play/pause/stop/setLooping/setVolume) and later probes for Google Game Services. These are startup trace leads, not functions this layer silently pretends to run.

## Read-only evidence from the actual files

- ARM64 1.4.13 IDA: JNI MusicPlayer initializer at ELF 0x50B580 resolves VM slots 21 (global reference), 31 (GetObjectClass) and 33 (GetMethodID). Instance descriptors: loadFile (Ljava/lang/String;)Z; play/pause/stop ()V; setLooping (Z)V; setVolume (F)V. The decompiler obscures some live register arguments, so retain actual JNI function descriptors rather than dropping x1.
- Stock setupNativeInterface at 0x507A7C uses FindClass (slot 6) for com/touchfoo/swordigo/Native, then NewGlobalRef (slot 21).
- Stock Caver::OpenAAssetFileDescriptor at 0x555314 opens the named asset, calls AAsset_openFileDescriptor, closes the asset handle, then lseeks the returned independent descriptor to outStart. Neo's trace shows this on title and bitmap UI textures. It does not authorize importing Neo's PVR or other patches.
- Historical trace is SwordfareNeo/build/boot-1413-no-sre.log. Evidence checked read-only. Independently run these code paths in the new guest before declaring any initializer reached.

## Interface and ownership

Map a bounded writable guest heap, guest JNIEnv/JavaVM pointers and their tables. Populate only the import trap/table slots the caller can dispatch. Route guest x0..x7 to Runtime::jni, Runtime::vm or Runtime::asset, and write the returned lane to x0. A nullopt result means terminate that guest call with diagnostic(); JNI/API-defined null and negative error values are explicit values, not nullopt.

Runtime is single-host-thread, one bootstrap scope. Handle words are guest-opaque IDs never host pointers. Explicit class/object and method registration makes missing Java behavior observable. No constructor, method, Google response, snapshot or music behavior is fabricated. A host callback must implement meaningful behavior appropriate to the runtime. For static callable registration, the callback receives a class alias; for instance registration it receives the object handle. Object/string argument words are checked, and FP callback inputs are normalized to jvalue-style float/double bits. The AArch64 va_list path copies values without touching the guest's va_list. Direct varargs with FP/stack operands and FP register returns are unsupported.

Implemented JNI seams: version, FindClass, object class, method IDs, local/global ref aliases, IsSameObject, supported direct/V/A call groups, UTF-8 byte string creation/copies/release, byte-array allocation/regions, GetJavaVM and single-thread GetEnv. There is no Java exception engine: unknown operations terminate by returning nullopt instead of continuing with fake JNI values; ExceptionCheck returns false only for the supported no-exception model. Handle/object and arena capacities are bounded, but copied guest strings/asset buffers are not reclaimed until Runtime teardown; repeated long-running game traffic needs allocator/lifetime expansion.

Android assets are resolved against a caller-owned extracted asset root, not a mounted APK. Relative canonical paths only, bounded read-only files, with parent escape and symlink escape rejected. Supports fromJava, open, read, buffer, length, remaining length, seek and close. AAsset_openFileDescriptor/64 accepts an optional caller-supplied opener that returns a descriptor in the existing guest FD namespace; the extracted file's offset is 0 and its bounded length is written in little-endian. AAsset_close does not close the independent descriptor. The callback is required because lseek/read/close must see the same FD; no parallel hidden table. Asset directories, compressed APK transport and host graphics/audio are not implemented. Do not bind the class library or asset layout as a general syscall sandbox; guest images here are the user-provided offline game bytes.

Reference contracts: https://docs.oracle.com/en/java/javase/21/docs/specs/jni/functions.html and https://developer.android.com/ndk/reference/group/asset. Build the isolated harness with:
```sh
c++ -std=c++17 -Wall -Wextra -Werror swordfare/android/runtime.cpp swordfare/android/runtime_test.cpp -o /tmp/swordfare-android-test
/tmp/swordfare-android-test "$(mktemp -d)/assets"
```

Test coverage: VM pointer marshalling; ref identity and release; string copy; static boolean JNI callback, AArch64 va_list float and jvalue float callbacks; byte regions; asset seek/read/close and traversal rejection. Does not run the original game.

## Offline interstitial lifecycle

Vanilla can query interstitial timing on a level change or when quitting to
the menu after progress exceeds 1%. The runner accepts the stock JNI
signatures and uses the supplied default interval without fetching remote
configuration. Loading an interstitial is inert and showing one returns
false, matching the original Java path when there is no AdsHelper. No ad
provider is connected and no visibility callback is fabricated.

On Fedora, replaying the same progressed, disposable save through the
town-to-house door reproduced the missing `getInterstitialAdInterval`
error on the old runner. The fixed runner completed 650 frames, saved the
expected `spawn_from_town_part1` destination and shut down cleanly.
