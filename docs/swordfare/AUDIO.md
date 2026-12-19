# Swordfare: original Android audio boundary

The unmodified Swordigo 1.4.13 build 49 ARM64 engine from the stock APKM
(SHA-256 `c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d`)
declares `libopenal-soft.so` and imports 29 AL/ALC functions. The bundled
ARM64 OpenAL image has SHA-256
`72957b36bef3fcf6474840d69fd9de9c709a1c217b296b3ac3f980069c1a1f78`.
These are evidence pins, not runtime files copied into Waygate.

The separately testable host-side module opens system `libopenal.so.1`,
owns and closes one playback context/device, and refuses to replace an
existing context. Start and stop run on the same runner audio-owner thread;
the module must outlive host dispatch calls. No default Waygate path links
or initializes this module. The null driver is test-only.

## Bridge inventory

The exact imported names are in `swordfare/audio/ImportInventory.h`.
The 27 standard AL/ALC functions resolve on the host test system. The
remaining stock imports, `alcResume` and `alcSuspend`, are Android-specific
and stay unresolved; Linux does not export them. Neo's adapter resumes or
ignores suspension in its own path; that behavior isn't inherited.

- AL buffer upload needs a bounded guest PCM range, validated format, byte
  size and rate. Object generation/deletion and `alListenerfv` marshal
  guest arrays rather than passing guest addresses across.
- AL source/listener float inputs must come from AAPCS64 floating registers;
  integer IDs, enum and size operands are scalars. Getter outputs are checked
  guest writable spans.
- ALC device/context handles exposed to the guest must be opaque, tracked
  guest handles, never real host pointers. Context ownership and current
  lifecycle calls need one guest adapter policy. The host resolver is for
  trusted runner call targets, not guest imports directly.

## Music is separate from OpenAL effects

The engine exports `Java_com_touchfoo_swordigo_MusicPlayer_initMusicPlayer`.
Stock APKM `base.apk` / `classes3.dex` declares Java MusicPlayer methods
`loadFile(Ljava/lang/String;)Z`, `play()V`, `pause()V`, `stop()V`,
`setLooping(Z)V`, `setVolume(F)V`, plus Android MediaPlayer
`onPrepared`/ `onError` callbacks. The JNI object/method and UTF-string
lifetime therefore need a separate bridge; resolving the AL imports alone
cannot restore music. Neo's historical ARM64 JNI bridge uses an MP3 decoder
and uploads PCM to OpenAL. That is a reference, not evidence of a working
new runner; none of its implementation is copied here. Future music work
should preserve async load/prepared behavior, volume and looping, validate
asset-relative paths, and release decoder/buffer/source in their owning
context.

## Verification

From the repo root run `bash swordfare/audio/test-local.sh`. The independent
C++17 smoke test runs Debug and optimized Release with `ALSOFT_DRIVERS=null`.
It checks context start/restart and isolation, resolves the 27 core names,
tests that the two outstanding Android imports don't bind, submits a real
mono PCM buffer, verifies the source attachment, and closes the context/device. This is
not guest dispatch, JNI audio, audible playback, or game boot.

## Typed guest adapter

`audio::GuestOpenAL::Supports(name)` identifies the 27 bound imports;
`audio.Dispatch(name, guest)` handles one typed call on a runner-owned
instance. Compile `GuestOpenAL.cpp` and `OpenALHost.cpp` and link the normal
guest-machine dependencies plus `-ldl`. No raw host data, stack pointer,
device or context address is returned to the guest. ALC tokens are per
adapter; AL scalar object names are validated against the context's tracked
buffers and sources. PCM is copied to temporary host storage after checking
the signed size and the guest readable span. Getter outputs and PCM/object
arrays validate their ranges. Scalar floating-point arguments come from
AAPCS64 FP registers, not from integer-register bits by coincidence.

The original IDA AudioSystem::CreateDevice confirms the default device,
null attributes, context bind and AL_NONE distance model. The Android-wide
`alcSuspend` and `alcResume` imports are called by the stock audio
interruption methods, not by CreateDevice. They remain explicitly unbound
until the runner has matching device-interruption semantics. Core
`alcSuspendContext` and `alcProcessContext` are already supported. Failed
guest marshaling is an import failure, not a fabricated OpenAL result.
This adapter targets the stock game's single playback device/context;
arbitrary named devices, multiple concurrent devices and capture are outside
scope.

Run `bash swordfare/audio/test-guest-local.sh` for the Dynarmic-driven
Debug/Release smoke under the null backend. It executes real A64 gate
instructions and exercises device/context tokens, guest PCM copy and source
attachment, scalar gain FP register marshalling, source controls, invalid
pointer and stale object rejection, and resource teardown. It does not run
the stock binary's audio setup or the Java music player.
