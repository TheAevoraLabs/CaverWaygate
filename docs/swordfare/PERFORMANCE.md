# Swordfare performance: Fedora Yoga stock replay

Stock Swordigo 1.4.13 (49) ARM64, default 960×540, offscreen SDL, dummy
audio, fresh copies of the same town save. The same 650-frame input replay
loaded town, then entered Hiro's house at frame 398. The save ended at
`town_herohouse` / `spawn_from_town_part1`. No original assets or saves
are included in the repository.

| Measurement | Starting implementation | Updated implementation |
| --- | ---: | ---: |
| Town-to-house update | 8,657.86 ms | 154.43 ms |
| Frame time p95 after frame 300 | 2.206 ms | 0.743 ms |

The separate instrumented run assigned 8.26 of 8.47 seconds in that
transition to `malloc`, `realloc` and `calloc`. Asset open and direct read
gates were about 4 ms combined. The guest allocator now uses a logarithmic
size lookup for normal allocations, address-ordered coalescing, and tail
reclamation. It still preserves explicit alignment and guest ownership.
Focused Clang allocator tests passed with and without ASan+UBSan.

The replay includes a separate roughly 194 ms cold town load; these
numbers are not wall-clock FPS, display latency, or a guarantee for every
scene. Linux SDL rendering, guest memory access, and lazy asset reading
contribute separately to normal frame time. To isolate guest memory
performance, set `SWORDF_DISABLE_RW_PAGE_TABLE=1`. Developer timing uses
`SWORDF_SMOKE_TIMINGS=1`; add `SWORDF_SMOKE_PC_PROFILE=1` for slow guest
PC and service timing breakdown. Profiling changes timing, so use the
uninstrumented replay to confirm final performance.

Waygate's Swordfare-only Engine settings save a Compact (640×360),
Default (960×540) or Sharp (1280×720) SDL launch resolution per profile.
This controls the game window, not an independent fullscreen render scale.
