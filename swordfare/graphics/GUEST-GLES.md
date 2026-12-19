# Swordfare guest GLES dispatch

`GuestGles1.cpp` registers no guest thunks itself. The host runner assigns an
import gate for each name in `vanilla-gles-imports.inc`, and may also assign
`glClientActiveTexture` when requested. Its handler invokes
`bridge.Dispatch(name, machine)`. `eglGetProcAddress` must return only
already-bound *guest* gate addresses for supported names, or zero.
No native pointers enter guest memory/registers.

Construct one bridge per guest/context. Call `Initialize(machine)` with the
context current on the host thread, **before** any guest call. Choose a free
64 KiB guest virtual range for the read-only GL string pool. Pass zero to
disable string queries. Then keep the context, guest mappings and bridge alive
through all graphics calls. Both allocations and readback are bounded.
The bridge advertises no optional GLES extensions until their corresponding
guest APIs have real implementations. Unsupported combinations return false;
they do not masquerade as successful writes or drawing.

All 56 direct GLES imports used by stock arm64 1.4.13 are routed; per-name list
in `vanilla-gles-imports.inc`. API coverage is not game-boot evidence:

- Integer inputs use x registers; scalar float arguments use separate FP
  registers; uncompressed texture data is read through the ninth argument at
  guest SP.
- Texture, buffer, uniform-style fixed-function vector setters and query
  output use host-owned storage, not guest pointer casts.
- Client vertex/color/normal/texture buffers snapshot bounded guest regions on
  draw and retain copied storage. Buffer-backed pointers and element offsets
  are host GL numeric offsets, not process memory addresses. CPU indices are
  validated and copied; CPU indices plus mixed CPU/VBO vertex sources retain
  the original index space. CPU vertex arrays combined with a native element
  buffer deliberately fail pending safe index range tracking.
- No GLX/WGL, guest EGL object allocator, arbitrary extension dispatch,
  injected renderer behavior or app launch logic is added here.

Run `bash swordfare/graphics/test-guest-local.sh` on the Yoga with the Dynarmic
dependencies described in `swordfare/cpu/README.md`. `OPT=-O0` exercises the
unoptimized path. This is an actual synthetic A64/Dynarmic import test using
the SDL3 offscreen Mesa GLES1 host, with native pixel checks, a guest-side
query result, immutable string memory, and unmapped memcpy rejection. It
does not replace original-game launch, UI or gameplay validation.
