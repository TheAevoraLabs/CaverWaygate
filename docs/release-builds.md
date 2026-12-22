# Waygate release measurements

The default Release uses **`opt-level = "s"`, ThinLTO, 16 codegen units, no
debuginfo, no incremental compilation, and symbol stripping**. Debug keeps full
DWARF, assertions and unwinding; GDB resolves `waygate::main` to its source
line. The Fedora Debug artifact compresses DWARF sections with the GNU linker,
not the executable. The previous debug executable is byte-for-byte unchanged.

## Compiler comparison

Fedora x86-64, Rust 1.99.1, identical isolated Xvfb/Mesa software sessions and
disabled background motion. Median of four launches per executable,
process start to first painted window, sampled at approximately 5 ms plus
X11 round trips. Memory is proportional set size (PSS) and resident set size
(RSS) from Linux's `smaps_rollup`, settled for 1.25 seconds after paint; it
does not estimate dedicated GPU memory. Sizes are decimal MB and process memory
is MiB. These are one-machine measurements, not GPU/cold-boot guarantees.

| Build | Executable MB | gzip -6 MB | First paint | RSS MiB | PSS MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Original development artifact | 140.07 | 40.89 | 1,174 ms | 243.2 | 190.6 |
| Original, strip-only | 82.58 | 26.17 | not measured separately | | |
| 3 / ThinLTO / 16 CGUs | 36.26 | 15.08 | 467 ms | 206.9 | 155.5 |
| 3 / ThinLTO / 1 app CGU | 36.01 | 14.99 | 450 ms | 204.5 | 153.1 |
| 3 / FatLTO / 16 CGUs | 30.63 | 13.67 | 472 ms | 203.4 | 152.4 |
| s / ThinLTO / 16 CGUs | 27.99 | 11.59 | 562 ms | 196.8 | 145.7 |
| z / ThinLTO / 16 CGUs | 27.86 | 11.43 | 614 ms | 199.8 | 141.8 |
| **Final Release** | **27.74** | **11.47** | **531 ms** | **201.4** | **149.9** |
| Full-symbol Debug | 232.65 | 134.28 | 1,309 ms | 246.0 | 193.1 |

The compiler sweep used the same codec/active scenery baseline. The final row
also aligns the direct TOML version with the build tool and skips the unused
second, darker backdrop blur. All three optimization levels were applied to
the whole dependency graph. The one-CGU test varied only the app crate; it
saved about 250 KB. The FatLTO comparison reused the same level-3 dependency
bitcode; that final link took about 4m40s and peaked at about 3.65 GiB.
Level z saved only 123 KB against the corresponding s build while delivering
the slowest first paint of the optimized matrix. Level 3 started faster,
but the final s build trades about 60 ms versus the 3/Fat sample for a smaller
launcher, less proportional memory, and a cheaper build. A separate real
Settings click-to-repaint check was 67 ms on Release versus 176 ms on the old
development build (one sample, not a latency guarantee). Screenshot comparison
showed a mean RGB deviation below 0.1 on a 255-level scale.

## ELF layout and dependency audit

| ELF section | Original MB | Release MB |
| --- | ---: | ---: |
| `.text` | 57.22 | 17.40 |
| `.rodata` | 4.46 | 3.16 |
| `.rela.dyn` | 6.27 | 1.89 |
| `.data.rel.ro` | 2.53 | 1.11 |
| `.eh_frame_hdr` + `.eh_frame` + `.gcc_except_table` | 10.63 | 3.95 |

An unstripped Release twin attributes text symbols approximately as follows:
Rust `core` and `alloc` 3.36 MB combined; D-Bus `zbus` and `zvariant`
2.26 MB; wgpu core/HAL and Naga 1.69 MB; GPUI and GPUI Linux 1.22 MB;
JPEG decoder 0.40 MB. This grouping is by demangled symbol name, not exclusive
crate accounting: inlining, generic instantiations and shared functions make
attribution approximate. Gzip numbers are archive-size estimates of the
unmodified binaries, not executable compression.

- GPUI Fast's broad default codec list was the source of EXR, TIFF and DDS.
  The pinned local manifest retains PNG, JPEG, WebP and GIF. GIF is used by
  GPUI's animation decoder; the catalog tests encode and thumbnail all four.
  Imported profile art is intentionally PNG. The Windows OS icon is an
  embedded PE resource, not a runtime ICO decoder. Other image formats no
  longer decode as catalog artwork; the placeholder remains available.
- The active Waygate renderer no longer compiles Horizon's Minecraft skies,
  rain or pixel scene, and embeds only the SVGs reachable via its controls.
  Native GPU creation and platform windows have not been replaced.
- TOML moved to the version already used by the resource build tool. Other
  duplicates (such as D-Bus and font stacks) come from independently pinned
  upstream platform crates; forcing them to one incompatible major version
  could break clipboard/accessibility/font support.
- Linux GPUI uses wgpu's Vulkan and GL paths and compiles WGSL at run time
  through Naga. These are the launcher renderers, independent of the
  game's renderer setting. The upstream Metal/native platform paths,
  X11/Wayland support, Fontconfig, and OS resources are retained. The ELF
  still uses system XKB/XCB and glibc rather than bundling them.
- Keep panic unwinding: the async executor uses panic-catching tasks and
  import staging relies on drop cleanup. Building with abort or dropping
  unwind metadata would change recovery and debugging behavior.
- The standard linker discards dead sections. Dynamic relocation and unwind
  overhead remain in legitimate runtime data. An experimental RELR link
  reduced the binary from 27.74 MB to 25.87 MB and relocation sections
  from 1.89 MB to 0.027 MB, but it adds a `GLIBC_ABI_DT_RELR` loader
  requirement. It is not the default. The Fedora
  executable already requires its toolchain's recent glibc; build on the
  oldest supported distribution/sysroot if distributing to older systems.

## Verification

11 offline regression tests passed: manifest and ZIP handling, package
verification, PNG/JPEG/WebP/GIF thumbnails, profile-specific settings,
and save/import flows. The installed Release imported a deflated TOML mod
and assets into a disposable profile. Its actual GPUI window painted and
responded to Settings/Close on X11; its Wayland window registered its native
app ID on Sway. A real RCSP smoke run completed Nightly Vulkan on Wayland,
Nightly OpenGL 3.3 on X11, and Light OpenGL ES 1.1 on X11, all with a
heartbeat and clean shutdown. No real saves were used.

Windows and macOS runtime builds are unverified, as are live store downloads
in this pass. The Windows/macOS target standard libraries and required
accessibility crates were not available in the offline Fedora toolchain.

## Independent release qualification

See [the stable launcher and independent release contract](RCSP.md#stable-launcher-and-independent-release-lifecycles).
Once the 0.2.1 native Windows gate passes, maintenance is the default scope.
The version of the engine is neither a launcher release trigger nor a manual
execution requirement; test the negotiated protocol and graceful standalone
fallback instead.
