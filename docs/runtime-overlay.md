# One Waygate F4 surface: architecture decision and feasibility

Status: **design and feasibility audit**. The existing GPUI settings window
stays available. No renderer, launcher, or session protocol changed in this
audit.

## Target

Waygate owns one GPUI Fast settings view, model, input state, and action
dispatcher. It renders a cropped UI surface offscreen. The engine process
composites the latest completed surface over its final game image, within
its existing window and immediately before presentation. Original Caver
keeps drawing exactly as before; it does not receive GPUI, Vulkan, or
Waygate object pointers. ReCaver Nightly, ReCaver Light, and Legacy use the
same settings view with controls enabled by their negotiated capabilities.
The launcher popup and offscreen path should use that same view.

## What the pinned code actually supports

Inspected Waygate's vendored `gpui-fast` 0.1.15 and the resolved
`gpui-fast-platform` / `gpui-fast-wgpu` 0.1.15 sources:

| Question | Finding |
| --- | --- |
| Can GPUI render without an OS window? | Source exposes a real GPU-backed Linux headless renderer with `test-support` or `bench-support` via `gpui_platform::current_headless_renderer`. This is distinct from `gpui_platform::headless()` alone, which does not provide a GPU surface. `HeadlessAppContext` and `Window::render_to_image` are test-support APIs, not a production surface in the shipped Waygate configuration. |
| What can we retrieve? | `WgpuHeadlessRenderer::read_image` returns packed RGBA8. It allocates a padded GPU staging buffer per capture, copies, waits for mapping/GPU completion, removes row padding and fixes BGRA channel order. This is CPU readback, not a shareable GPU handle. |
| Can we alpha-compose the stock output directly? | No transparent margin as shipped. The Linux headless renderer selects opaque alpha and calls `render_frame` with opaque black and its premultiplied flag false. The core accepts a target, clear color and alpha option, so a narrow opt-in transparent adapter is plausible; it must be built and pixel-tested rather than assumed. |
| Does that API cover Windows? | The pinned platform factory returns no headless renderer on Windows. The Linux path is the initial feasibility target; keep the popup fallback until a Windows headless producer is verified. |
| Is zero-copy available? | The audited headless target is private and has no external-image / sync-handle export in this API. Do not choose a new GPU transport or dependency based on that API. |

A headless GPUI fixture did not compile offline because the optional feature
needed `gpui-pre-bench-metrics`, which was absent from the local cache. No
GPUI headless pixel values, timing or alpha fix have been measured. No new
dependency or feature was enabled in Waygate.

**Measured separately on the Yoga:** a tiny native GLES 1.1 test uploaded
synthetic premultiplied RGBA8 and composed it over blue with
`ONE, ONE_MINUS_SRC_ALPHA`. Alpha zero left the background at
`(0,0,128,255)`; half-alpha red produced `(128,0,64,255)`. This proves
the GLES consumer operation, not GPUI acquisition, process transport or
safe injection into a live game frame.

## Sequence and integration points

1. **Verify a production-capable producer.** First run the pinned headless
   proof on Linux using the real settings view, including text and a
   transparent margin, with no compositor surface. For a first demo a
   tightly bounded opaque panel can be composited as a rectangle, without
   assuming the current capture preserves alpha. For the final surface,
   expose a small opt-in transparent rendering entry point; test alpha 0
   outside the view, correct partially transparent edges, glyphs, stride,
   and color/alpha behavior at multiple scales. Do not use the test
   dispatcher as Waygate's long-term runtime. Measure p50/p95 capture cost
   before changing the renderer or transport.
2. **Start with CPU pixels.** Keep RCSP as the negotiated control plane;
   don't attach large images to log lines, use the Legacy ELF-plan stdin,
   or put pixels in SRE. Send a bounded, versioned frame descriptor
   (generation, sequence, physical size, stride, position, alpha/color
   format) separately from pixel bytes. Use a small ownership-tracked
   shared-memory ring (two/three buffers), latest-wins, writable only by
   the Waygate producer. The engine skips stale/incomplete frames and
   never waits for Waygate/GPU readback on its frame loop. Publish only
   dirty frames, crop to panel bounds, and cap update rate; unchanged
   frames can reuse the uploaded texture. For scale: 640×480 RGBA8 is
   about 1.17 MiB per frame; at 30 updates/s about 35 MiB/s of pixel data
   before counting GPU readback and upload.
3. **Blend once inside each engine process.** Legacy: after final guest
   draw and diagnostic capture, before `Gles1Context::Swap`, host-only
   GLES1 textured quad with a verified premultiplied/color contract. Draw
   only to the final drawable, with state and guest GL error preservation
   verified. Light: compatibility GL, after `WriteScreenshot` and before
   `SwapBuffers` in `engine/desktop/DesktopMain.cpp`. Nightly: a
   color-only load/preserve pass on the final Vulkan swapchain image, after
   post-processing and game-only capture, before submit/present; see
   `VulkanBackend.cpp` and `VulkanSwapchain.cpp`. Do not put the overlay
   into scene shading, HDR tonemapping, or guest framebuffers. Verify
   MSAA/direct paths, fullscreen, HiDPI, swapchain recreation and the
   no-overlay pixel invariant.
4. **Route inputs explicitly.** F4 requests overlay open; switch input
   focus only once an interactive frame has been accepted. Release
   gameplay keys/touches first. Route normalized mouse, keyboard, wheel,
   and focus to GPUI against the displayed viewport generation; do not
   run both gameplay and overlay handlers. F4/Esc-close, focus loss,
   Waygate disconnect, and stale generation clear overlay input and
   restore game focus. Intercept the app's ordinary F4 behavior only
   when the common overlay capability has been negotiated. Keep fullscreen
   and settings on typed existing engine action routes, not direct
   renderer-state writes.
5. **Consider hardware sharing only after measurement.** Require matching
   adapter and format/modifier plus export/import and acquire/release
   synchronization, and device-reset/recreate behavior. Linux DMA-BUF
   with EGL/Vulkan import is one candidate, not an existing GPUI export
   path. Keep CPU transfer and popup fallbacks; don't design the RCSP
   messages around a single OS handle type.

Exit criteria: same GPUI view on all three engines; no additional game
window when the integrated overlay is active; unchanged closed-state game
frames and guest state; clean focus, device resize and disconnect behavior;
a measured producer cost and game-frame overhead per renderer. No claim of
working transparency or zero-copy until those tests pass.
