# Engine settings: ReLaunch to Waygate

## Source and ownership

ReLaunch's Engine tab is wired in `android/kiwi/app/src/main/java/in/aevora/relaunch/SettingsFragment.java` in CaverEngine. The `Native.java.in` template is the Java bridge; its settings helpers write native text preferences in **Documents**, not JNI setter calls. Runtime initialization does cross JNI, including the renderer and Vulkan surface handoff in `engine/platform/NativeJNI.cpp`.

For desktop RCSP sessions, `ResourceFetch.cpp::DocumentsDirectoryPath()` resolves to the passed **save directory**. Waygate uses each profile's own `saves/` directory for the engine preferences. It does not copy an engine preference into the launcher library. The library stores only per-launch values that do not have an equivalent native file. New saves, mods and settings remain isolated by profile. Duplicates copy the exposed engine preferences without copying game progress; a restore gets its backed-up Documents contents, and a catalog upgrade retains the previous profile's engine preferences.

## Android Engine tab audit

| ReLaunch setting | ReLaunch default, choices and persistence | Applying it in Caver | Waygate |
| --- | --- | --- | --- |
| Renderer | Vulkan if bundled or natively supported; otherwise ES. `Documents/render_backend.txt`: `vulkan` or `es1`. | Java chooses the OpenGL or Vulkan game activity; NativeJNI establishes the engine context and Vulkan surface. Android can hand off to another activity. | Nightly defaults to Vulkan and offers legacy ES 1.1. OpenGL 3.3 requires **Use deprecated rendering backends** (`deprecated_renderers.txt` set to `on` in the same profile). Reads the native file first. The old Waygate switch's false value meant “use engine settings”, not an OpenGL selection; true already matches the new default. Light remains fixed-function ES 1.1 and does not overwrite the saved Nightly choice. |
| Vulkan quality | Pro Vanilla; `pro_vanilla`, `Auto`, `Performance`, `Balanced`, `High` in `Documents/vulkan_quality.txt`. | `VulkanBackend.cpp::StoredQualityMode()` loads the mode; Pro Vanilla changes shader/swapchain features. Android Auto moves between tiers against its budget. | Writes the same file. The desktop engine already maps old Auto to Balanced and controls adaptation separately. Existing Auto files are preserved until explicitly changed. |
| Adaptive GPU target | 60 FPS; 30, 45, 60, 90, or 120. `launcher_ui:vulkan_budget`; shown for Android Auto. | `EngineRuntime.configureVulkan()` sets `CAVER_VULKAN_TARGET_FPS` before startup. `VulkanQualityConfig()` accepts 24–240; it sets a frame-time budget, **not a frame limiter**. | Same presets and environment variable. Shown when desktop Vulkan adaptation is active. |
| Pro Vanilla MSAA | On; on/off in `Documents/pro_vanilla_msaa.txt`. | `RenderBackendPreference.cpp::ProVanillaMSAAEnabled()`; `VulkanBackend.cpp` applies it to Pro Vanilla's swapchain, subject to device support. | Same file; only shown for Vulkan Pro Vanilla. |
| GPU timing samples | Off; on/off in `launcher_ui:vulkan_sampling`. | `EngineRuntime.configureVulkan()` sets `CAVER_VULKAN_PERF_LOG=1`. `RenderPerformance.h` enables periodic timing logging when it is present. | Same launch variable; unset when off. Vulkan only; output is in the session log. |
| OpenGL frame limit | 60; 30, 60, 90, 120, or 180. `fps:fps` SharedPreferences. | `GameRenderer.java` reads the preference and paces Android's OpenGL loop; it is not a Caver save preference or a desktop launch flag. | Not exposed as a nonfunctional setting. Desktop currently uses VSync and its fixed fallback pacing. A matching control needs a desktop frame-cap API. |
| Original pause menu | Off; on/off in `Documents/original_pause_menu.txt`. On aliases: `on`, `1`, `true`. | `GameOptions::LoadFromFile()` loads the sidecar alongside `options.gopt` and uses that flag for the pause-menu UI. The in-game toggle can update engine state and save it. | Same native file; writes the sidecar without replacing `options.gopt`, controls, or progress. |
| F3 volume-button chord | On; on/off in `f3_chord:enabled`. | Android key dispatch maps a volume-button chord to native `toggleF3Overlay()`. | Android button binding is omitted. Desktop uses F3 and Shift+F3 in `DesktopInput.cpp`. Enable Console & F3 overlay for this profile to use them in Waygate. |
| Hook backend | ProHook; ProHook or GlossHook in `hook_backend:use_prohook`. | Android `ModLoader.java` uses ProHook only for the bundled engine, otherwise the compatible loading path. | Omitted: desktop uses ReCaver's native explicit-mod session loader, not the Android hook selector. |

The ReLaunch **Launcher** and **Support** tabs also contain local player identity, launcher glass, Android updates, asset import/clear, runtime details, reports, logcat, crash sharing and community links. They do not change Caver rendering or gameplay settings. Waygate keeps its existing desktop assets/import, appearance and session log workflows separate.

## Desktop-only choices

- **Vulkan adaptive quality and resolution cap:** `DesktopPerformance.h::Settings` reads `saves/desktop_performance.txt` as `v1 mode width height enabled`. Its defaults are native resolution and adaptation enabled. The cap cycles through Native, Full HD short edge, and 95% through 50%; an engine-configured custom box is preserved and remains selectable. Vulkan Pro Vanilla does not use this adaptive pipeline.
- **OpenGL 3.3 quality:** `GL3Backend.cpp` uses `graphics_preset.txt` through `GraphicsQualityPresetLoad()`. Choices are Pro Vanilla, Performance, Balanced, High (engine default), and Ultra. Light/legacy ES 1.1 does not expose these shader presets.
- **Console and F3 overlay:** Waygate continues to launch with `--no-console` unless explicitly enabled for the profile. That command-line flag also disables the native F3 shortcuts.
- **Startup window mode:** Windowed, Maximized (`--maximized`) or Fullscreen (`--fullscreen`) via ReCaver's existing command line.

## Applying changes and renderer failure

Waygate's engine file controls are disabled while the profile is running. Current RCSP/1 accepts heartbeat and quit, not live settings commands. Changes made inside ReCaver still use its own live support; Waygate reads the native settings files again rather than overwriting those choices from a launcher cache. Vulkan startup variables and startup window mode apply on the next launch.

Waygate passes a single explicit renderer and waits for the engine's active-backend report as well as the RCSP handshake. If the selected renderer fails or the startup renderer does not match, Waygate stops the session with a diagnostic. Some existing engines may internally attempt context fallback before reporting failure; Waygate neither retries with OpenGL nor accepts that fallback as a running session. No defaults or configuration behavior were changed in the engine or in Android.
