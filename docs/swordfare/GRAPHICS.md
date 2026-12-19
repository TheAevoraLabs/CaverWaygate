# Swordfare: native GLES 1.1 host context

The pinned original Swordigo Android ARM64 ELF (SHA-256
`c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d`)
imports 56 direct GLES entry points from its `libGLESv1_CM.so` dependency
and `eglGetProcAddress` from `libEGL.so`. The exact direct GLES names are in
`swordfare/graphics/vanilla-gles-imports.inc`, extracted from the ELF's
undefined dynamic symbols. String evidence also includes optional OES
framebuffer/mipmap, map buffer, draw texture, matrix palette, and query
matrix functions: these are not all guaranteed or necessarily invoked.

## Choice and verification

A dedicated SDL3 process can request an ES 1.1 profile. On Fedora Yoga
with SDL3 3.4.20, the offscreen driver created an actual EGL-backed
**OpenGL ES-CM 1.1 Mesa 26.2.6** context on the Intel Arc iGPU. This is
genuine fixed-function GLES; no desktop core-profile shim, renderer
enhancements, shader reimplementation, or real desktop window was used.
See the SDL3 notes for
[context creation](https://wiki.libsdl.org/SDL3/SDL_GL_CreateContext),
[EGL display retrieval](https://wiki.libsdl.org/SDL3/SDL_EGL_GetCurrentDisplay),
and [native procedure lookup](https://wiki.libsdl.org/SDL3/SDL_GL_GetProcAddress).

From the Waygate checkout, use the standalone target:

```sh
build=$(mktemp -d)
cmake -S swordfare/graphics -B "$build" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$build"
SDL_VIDEODRIVER=offscreen ctest --test-dir "$build" -V
```

Debug and Release both passed on the Intel iGPU using `-Wall -Wextra -Werror`.
The smoke resolved all 56 direct imports, verified a 24-bit depth / 8-bit
stencil backbuffer, rendered a client-array triangle using fixed-function
matrices/color, sampled triangle/background pixels, and swapped the offscreen
window. The OES framebuffer path uploaded a real texture, attached it,
verified framebuffer completeness, then cleared and inspected a pixel.
An earlier offscreen triangle-only smoke also passed on Mesa llvmpipe.
Successful resolution does not assert correct execution of every operation.

## Keep host addresses out of the guest

`Gles1Context` is deliberately a main-thread host component for an isolated
Swordfare runner. It is not part of Waygate's normal startup; it sets
process-local SDL GL attributes when creating the dedicated context and
does not touch user settings, renderers, or CaverEngine.

- Direct GLES relocations eventually need typed guest ARM64 bridge stubs
  bound to the native functions, with appropriate integer, FP and memory
  marshalling. Native x86-64 procedure/data pointers are not guest addresses.
- Marshal client arrays, textures, output pointers and VBO-relative offsets
  explicitly. Copy GL version/extension strings into guest-owned memory.
  Keep the native context current on the thread issuing GL work.
- Model `eglGetProcAddress` as a guest lookup over validated,
  advertised bridged GLES extensions. Return the guest stub address, not an
  SDL pointer. Return null for unimplemented/unsupported names; no fake
  extension string or success. A Mesa dispatch trampoline can exist even
  when the extension is not supported.
- The hardware advertises OES framebuffer support but **not** IMG PVRTC.
  The original `PVRTTextureLoadFromPointer` checks
  `GL_IMG_texture_compression_pvrtc` at ELF VA `0x592594`; its software
  path calls the original ELF's `PVRTDecompressPVRTC` at `0x592b14` and
  uploads RGBA through `glTexImage2D` at `0x592b3c`. Preserve the real
  capability result and allow that guest fallback. No foreign texture
  decoder or texture assets should be imported to cover this path.
  This path was established from disassembly, not executed in-game.

The next integration gate is a guest ARM64 graphics import reaching a
typed host bridge and displaying pixels. This proof exercises host GLES
routing and real pixels, not guest graphics, production boot, or gameplay.

## Legacy presentation and Plains portal check

The original Android ARM64 binary still submits its OpenGL ES 1.1
fixed-function commands. On Linux desktop, Waygate now executes those
commands on desktop OpenGL compatibility, matching the fixed-function
lighting path used by ReCaver Light. Native GLES is the fallback when a
compatibility context cannot be created. No shader, saturation filter,
brightness multiplier, or change to shared assets is involved. The guest
still sees its GLES API contract. On desktop GL the bridge decodes ETC1 to
RGBA8 instead of forwarding the unsupported Android-specific compressed
format enum; on GLES it preserves the native ETC1 path.

**Matched scene:** the user’s Plains portal was reproduced from a disposable
copy of the same save, at 960×540 on Mesa 26.2.6 / Intel ARL. ReCaver Light
in fixed-function `es1` mode and the old Legacy GLES path submitted very
similar directional light and material values. Forcing the same CPU ETC1
decode while keeping the GLES host did not change the captured frame.
Changing only the host API (with required ETC1 decoding on desktop GL)
matched the darker response. An identical synthetic texture/normal/light
test produced RGB 192 on GLES and RGB 64 on desktop GL, with both reporting
no GL error. This isolates a host fixed-function response difference, not
missing textures or an old shader. At the same Legacy grass pixel, the old
GLES value was (99,255,0) and the corrected value was (47,130,0). Light's
camera and desktop HUD still differ, so do not claim pixel parity across
engines. Tablet framing uses the original Android JNI flag and is the
default, not a camera rewrite.

The tested compatibility and explicit GLES fallback runs each completed
550 frames and shut down cleanly. `SWORDF_FFP_CONTEXT=gles` explicitly
requests native GLES for comparison; `SWORDF_HUD_LAYOUT=phone` restores
the original phone presentation for developer runs. Window presets,
fullscreen and F4 remain separate from the fixed-function host choice.
F4 opens the Waygate GPUI popup; F11 toggles fullscreen. The popup
applies live display options and does not draw over the game.
