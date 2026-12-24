# PROJECT ECHO — ECHO-01: Native F3 Debug HUD Backport

**Target:** Swordfare Legacy runtime (Swordigo 1.4.13 build 49 ARM64)  
**Primary repository:** `CaverWaygate` (branch `project-echo/echo-01`)  
**Reference repositories:** `CaverEngine`, `ReCaver-SDK` (read-only)  
**Credit:** Quantum Creeper / Aevora Labs

---

## 1. Mission & Summary

ECHO-01 backports ReCaver's modular Minecraft-style F3 Debug HUD (`F3DebugOverlay` + `DebugTelemetry`) into the unmodified stock Android ARM64 `libswordigo.so` (1.4.13 build 49, GNU build ID `e873fdc863ac0e1f90db78fcc385f1168893a443`, SHA-256 `c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d`) executing under Swordfare on Linux x86_64.

Key properties:
- **100% Native Guest Rendering:** All rectangles, borders, drop-shadowed glyphs, and the 120-bar frame-time graph are batched into stock `Caver::Sprite` instances and drawn through `Caver::GUIView::SetOrthoProjection`, `Caver::RenderingContext`, and `Caver::Font::SmallDefaultFont()` (`megalopolis_10`) on Swordfare's existing GLES1 translation path.
- **Zero Stock Binary Modification:** `libswordigo.so` is unmodified and verified by SHA-256 and build ID in `swordfare-preflight`.
- **Coherent Host-to-Guest Telemetry:** A versioned, fixed-width C ABI (`SwordfareTelemetrySnapshotV1`, 736 bytes) transfers host frame timings, rolling 120-frame percentiles, renderer/display state, and Dynarmic/mod/hook counts in a single validated `guest.write` call per frame.
- **Near-Zero Hidden Overhead:** When F3 is off, `echo_f3` adds ~0.045 ms median frame time (`p50 = 0.570 ms` vs `0.525 ms` vanilla).

---

## 2. Stock ABI & Symbol Audit

Inspected `libswordigo.so` dynamic exports (`llvm-nm -D`), `swordfare/preflight`, `swordfare/sre/gameplay_hooks.cpp`, `swordfare/cpu/guest_machine.h`, and IDA ARM64 evidence in `CaverEngine/reference/ida-arm64/`.

### 2.1 Dependency Classification

| Symbol / Subsystem | Classification | Evidence / Decision |
|---|---|---|
| `_ZN5Caver13GameSceneView6UpdateEf` | Available & verified in stock | Hooked via `GlossHookByName` to track live `GameSceneView*` and poll telemetry/toggles. |
| `_ZN5Caver13GameSceneView8DrawRectEPNS_16RenderingContextERKNS_9RectangleERKNS_7Matrix4E` | Available & verified in stock | Hooked via `GlossHookByName` to render F3 after original scene, HUD, and `DebugInfoOverlay`. |
| `_ZN5Caver13GameSceneView20ResetSceneControllerEv` | Available & verified in stock | Hooked to clear `active_view` on scene/controller reset. |
| `_ZN5Caver13GameSceneViewD2Ev` | Available & verified in stock | Hooked to clear `active_view` on `GameSceneView` destruction. |
| `_ZN5Caver13GameSceneView15ToggleDebugInfoEv` | Available & verified in stock | Invoked on `Ctrl+F3` sequence change. |
| `_ZN5Caver7GUIView18SetOrthoProjectionEPNS_16RenderingContextERKNS_7Matrix4E` | Available & verified in stock | Called on live `GameSceneView*` before drawing `Sprite` batches. |
| `_ZN5Caver16RenderingContext17SetIdentityMatrixEv`, `SetBlendingEnabledEb`, `SetBlendFuncEjj`, `UseProgramEj` | Available & verified in stock | Matches `FontText::DrawSubstring` GLES1/program state sequence. |
| `_ZN5Caver16RenderingContext12WhiteTextureEv` | Available & verified in stock | Returns `boost::intrusive_ptr<Texture>` via AAPCS64 `x8` indirect result (`CallSret1`). |
| `_ZN5Caver4Font15SmallSystemFontEv` | Available in stock, missing asset | Calls `FontWithName("arial_12")`, whose `.fnt`/`.pvr` is absent in Swordigo assets (`texture == nullptr`). |
| `_ZN5Caver4Font16SmallDefaultFontEv` | Available & verified in stock | Loads `megalopolis_10` (`font_megalopolis_10_2x.fnt/.pvr`); used as active F3 font. |
| `_ZN5Caver4Font29KerningBetweenGlyphsAtIndicesEii` | Available & verified in stock | Used for glyph kerning in `MeasureTextWidth` and `DrawGlyphRun`. |
| `_ZN5Caver6Sprite4InitERKN5boost13intrusive_ptrINS_7TextureEEEiib`, `ClearEv`, `AddRectangle...`, `Draw...`, `D2Ev` | Available & verified in stock | `InitWithMaxRectangles` is not exported (inlined wrapper); `Sprite::Init(tex, n*2, n*4, true)` is exported and used directly. |
| `_ZN5Caver14TextureLibrary13sharedLibraryEv`, `TotalByteSizeEv` | Available & verified in stock | Reports live texture memory usage in bytes. |
| `_ZN5Caver12MeshInstance22NumStaticVerticesDrawnEv`, `NumSkinnedVerticesDrawnEv`, `NumTrianglesDrawnEv`, `ResetDrawCountersEv` | Available & verified in stock | Per-frame vertex/triangle counters; reset only when `DebugInfoOverlay` is not in mode 1. |
| `_Z6lua_gcP9lua_Stateii`, `_Z10lua_gettopP9lua_State` | Available & verified in stock | Queries live `lua_State*` at `Scene + 40` (`ProgramState::m_luaState`) for Lua 5.1 KB and stack depth. |
| `GlossInit`, `GlossHookByName`, `GlossHookDelete` | Available via Swordfare | Resolved by `swordfare::sre::GameplayHooks` (`libGlossHook.so`). |
| `swordfare_sre_get_telemetry_v1` | Available via Swordfare (new) | Added to `swordfare/sre-sdk/sre_v1.h` and `init_probe.cpp` (`sre_telemetry_gate`). |
| `Font::DynamicFont`, `SimulationClock`, `DevRuntimeState`, `World3DSession`, `ModLoader`, `VulkanBackend` | ReCaver-specific / Excluded | Replaced by stock `SmallDefaultFont()`, Swordfare host timings, and Swordfare mod/hook counts. |

### 2.2 Verified Stock Struct Offsets (ARM64)

- `GUIView`: `+148` `Rectangle bounds`
- `GameSceneView`: `+256` `GameSceneController*`, `+288` `DebugInfoOverlay*`
- `DebugInfoOverlay`: `+360` `m_numStaticVertices`, `+364` `m_numSkinnedVertices`, `+368` `m_numTriangles`, `+372` `m_mode`
- `GameSceneController`: `+8` `GameState*`, `+32` `Scene*`, `+100` (`56+44`) `CameraController::m_zoom`, `+104` (`56+48`) `CameraController::m_currentPos`, `+216` `SceneObject* m_heroObject`, `+224` `CharControllerComponent*`, `+232` `EntityComponent*`
- `GameState`: `+248` `std::__ndk1::string m_currentLevelName` (24-byte libc++ SSO string)
- `Scene`: `+40` `lua_State*` (`ProgramState::m_luaState`), `+200` (`184+16`) `m_objectsByIdentifier.size()`, `+256` `_collisionSetCount`
- `SceneObject`: `+120` `Vector2 m_velocity`, `+128` `Vector3 m_position`
- `EntityComponent`: `+120` (`112+8`) `m_field8` (`< 0.05f` = grounded), `+136` (`112+24`) `m_onSteepGround`, `+228` (`112+116`) `m_enabled`
- `CharControllerComponent`: `+580` `m_isJumping`, `+596` `m_isFalling`
- `Font`: `+24` `Texture*`, `+32..+40` `vector<Glyph>` (stride 44), `+56..+64` `vector<int> glyphIndexForChar`, `+92` `Rectangle boundingBox`
- `Sprite`: `sizeof == 88`

---

## 3. Architecture & Design Decisions

### 3.1 Guest GUI Integration & Lifecycle

Rather than subclassing `Caver::GUIView` across a `-nostdlib` guest module boundary (which would require synthesizing a 38-slot `GUIView` vtable and cross-module `boost::detail::sp_counted_impl_p` ownership), `libecho_f3.so` hooks `GameSceneView::Update`, `GameSceneView::DrawRect`, `GameSceneView::ResetSceneController`, and `GameSceneView::~GameSceneView` via `GlossHookByName`:
- Extension state (`EchoState g_echo`) is entirely extension-owned; `GameSceneView` layout (`0x1B8` bytes) is untouched.
- `ResetSceneController` and `~GameSceneView` clear `g_echo.active_view` so stale pointers cannot survive scene transitions, save reloads, or menu returns.
- `echo_f3_fini` (`__attribute__((destructor))`) deletes all four GlossHook handles and destroys both `Sprite` buffers cleanly on shutdown.
- **MeshInstance Counter Ownership:** `DebugInfoOverlay::Update` only calls `MeshInstance::ResetDrawCounters()` when `m_mode == 1`. When `DebugInfoOverlay` is in mode 1, `echo_f3` reads its cached counters without resetting; otherwise `echo_f3` reads `MeshInstance` counters and calls `ResetDrawCounters()` once per frame.

### 3.2 Rejected Approaches

1. **Host-side ImGui/GPUI overlay:** Rejected per mission; would bypass guest Caver rendering and distort guest/host separation.
2. **Direct `GUIView` C++ subclassing in guest `.so`:** Rejected due to `boost::shared_ptr` `sp_counted_base` cross-module allocator/vtable coupling in a `-nostdlib` NDK module; hooking `GameSceneView::DrawRect` and calling `GUIView::SetOrthoProjection(view, ctx, transform)` achieves identical native orthographic rendering with zero vtable fragility.
3. **Using `Font::SmallSystemFont()` (`arial_12`) without fallback:** Rejected after runtime inspection showed `font_tex == nullptr` in Swordigo's stock assets; resolved by falling back to `Font::SmallDefaultFont()` (`megalopolis_10`).
4. **Marking `mod_init` with `__attribute__((constructor))`:** Rejected because `swordfare-preflight` already registers `mod_init` in the module initializer list, causing double-execution and duplicate-detour warnings.

### 3.3 Host-to-Guest Telemetry Contract (`sre_v1.h`)

`SwordfareTelemetrySnapshotV1` (`sizeof == 736`, `version == 1`) is populated by `Probe::build_telemetry_snapshot()` in `swordfare/runner/init_probe.cpp` and copied into guest memory by `swordfare_sre_get_telemetry_v1(out, out_size)` after validating alignment (`out % 4 == 0`), size (`8 <= out_size <= 736`), and `guest.write` bounds.

### 3.4 Input Handling

In `swordfare/runner/init_probe.cpp`:
- `F3` (no modifiers): toggles `Off <-> Compact` (or `Expanded -> Off`).
- `Shift+F3`: toggles `Compact <-> Expanded`.
- `Ctrl+F3`: increments `orig_debug_toggle_seq` to invoke `GameSceneView::ToggleDebugInfo()`.
- Key-up and key-down for `F3` are consumed before `desktop_key()` so gameplay never receives unintended input, and `event.key.repeat` is ignored. `F4`, `F10`, `F11`, and `F12` remain unchanged.

---

## 4. Build Instructions

### 4.1 Build `swordfare-preflight` and `swordfare-runner`

```sh
cargo build --locked --release --manifest-path swordfare/preflight/Cargo.toml --target-dir target/echo-preflight
DYNARMIC_SOURCE=~/CaverWaygate/deps/dynarmic DYNARMIC_LIB_DIR=~/CaverWaygate/deps/dynarmic/libs \
  bash swordfare/runner/build-local.sh target/echo-build/swordfare-runner
```

### 4.2 Build `libecho_f3.so` and Generate Preflight Plan

Requires Android NDK r27d (`ANDROID_NDK_HOME`) and verified stock `libswordigo.so` (`SWORDF_STOCK_SO`, defaults to `~/.local/share/caverwaygate/legacy-engine/libswordigo.so`):

```sh
bash swordfare/echo-f3/build.sh target/echo-build/libecho_f3.so
target/echo-preflight/release/swordfare-preflight --write-plugin-plan target/echo-build/libecho_f3.so > target/echo-build/echo_f3.plan
```

---

## 5. Qualification & Performance Results

Tested on Linux x86_64 with `OpenGL ES-CM 1.1 Mesa 26.2.6` (`Mesa Intel(R) Graphics (ARL)`), verified stock `libswordigo.so` (1.4.13 b49), and legitimate staged Swordigo assets.

### 5.1 600-Frame Gameplay Benchmark (`perf_after_frame_300`, frames 300..599)

| Configuration | `p50_ms` | `p95_ms` | `p99_ms` | `mean_update_ms` | `mean_draw_ms` | Overhead vs Vanilla (`p50`) |
|---|---|---|---|---|---|---|
| Vanilla (no plugin) | 0.525 | 0.721 | 3.420 | 1.254 | 0.459 | — |
| ECHO-01 (F3 Off) | 0.570 | 0.738 | 2.595 | 1.275 | 0.479 | +0.045 ms (+8.6%) |
| ECHO-01 (F3 Compact) | 0.819 | 1.002 | 2.890 | 1.284 | 0.719 | +0.295 ms |
| ECHO-01 (F3 Expanded) | 1.386 | 1.676 | 3.395 | 1.288 | 1.280 | +0.862 ms |

### 5.2 Functional Qualification Checklist

- **Compact (`F3`) & Expanded (`Shift+F3`):** Verified in `town_herohouse` and `town_part1`; live host FPS, stage timings, percentiles, frame-time graph, scene/object/collider counts, hero XYZ/Vel/State, camera pos/zoom, texture memory, vertex/triangle counts, Lua 5.1 KB/stack, and mod/hook counts all render and update cleanly.
- **Repeated toggling & movement/combat:** Exercised `f3` / `shift-f3` toggling, running, jumping, sword swing, and door transition (`town_herohouse` -> `town_part1`) over 700 frames with `registered_destructors_finished=true`.
- **Multi-mod compatibility (`Gesty v2.0` + `ECHO-01`):** Loaded `libgestureswordigo.so` (slot 0) + `libecho_f3.so` (slot 1) via `SWORDF_DEV_PLUGIN_DIR`; 17 live hooks active (13 Gesty + 4 ECHO-01), 350 frames rendered, clean destructor teardown.
- **SRE unit test:** `swordfare/sre/lifecycle_test.cpp` compiled and passed.

### 5.3 Known Limitations

- **Windows execution:** Unqualified (native Windows Swordfare runner remains unverified).
- **`Ctrl+F3` original `DebugInfoOverlay`:** `GameSceneView::ToggleDebugInfo()` executes without crashing, but stock `DebugInfoOverlay` uses `Font::SmallSystemFont()` (`arial_12`), which lacks a font texture in stock Swordigo assets, so its labels render blank.
- **Font glyph set:** Stock `megalopolis_10` lacks `|` and `&` glyphs; ECHO-01 uses `-`, `,`, and `/` separators.
- **Packaging:** `libecho_f3.so` is built reproducibly via `swordfare/echo-f3/build.sh`; Waygate store/archive bundling remains under BUG-005.

---

## 6. Further Native Backporting Opportunities

- **In-guest Console / Command Palette:** Hook `GameSceneView::HandleKeyboardEvent` + `GameSceneView::DrawRect` using the same `Sprite` + `SmallDefaultFont` pattern.
- **Collision & Hitbox Wireframe Overlay:** Use `Sprite::AddLine` on `SceneGrid` / `CollisionShapeComponent` entries during `GameSceneView::DrawRect`.
- **Richer SRE Telemetry (`v2`):** Add Dynarmic JIT block cache size / hit rate counters from `GuestMachine` if exposed in future `cpu/` updates.
