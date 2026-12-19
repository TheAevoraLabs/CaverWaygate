# Swordfare Legacy on Windows: development status

The Legacy launcher path remains Linux-only. None of the components below
makes Waygate capable of launching Legacy on Windows yet. Launcher-only
releases use `--no-default-features`; they do not compile the Rust preflight
dependency or ship the native runner. Nightly and Light are independent.

## Host adapters

- The runner opens its standard input in binary mode on Windows before
  consuming the ELF load plan. The byte format is unchanged.
- The Windows OpenAL adapter looks for `OpenAL32.dll` in the executable
  directory and System32, not the profile, mod, or working directory. Linux
  continues to use `libopenal.so.1`.
- Host process ID, the five supported guest clocks, and kernel-backed random
  bytes have native Windows adapters. Windows uses CNG for ordinary
  `getrandom(..., 0)` requests and returns Android `ENOTSUP` for Linux-specific
  entropy-pool and nonblocking flags. Linux flag handling is unchanged.
- JNI asset reads have a Windows adapter with pinned directory handles,
  single-component lookup, and reparse-point refusal. This is read-only;
  it is not the guest file-descriptor, save, or Kiwi VFS implementation.
- These are host changes, not additions to the guest mod API. Do not import
  private CaverEngine source into Waygate. Its OS layer is a reference for
  host-API design, not a replacement for the Android guest layer.

## Remaining qualification

1. Implement Windows music and guest file I/O and qualify JNI asset reads. Match the existing
   Linux invariants: pin roots, resolve components relative to held
   directory handles, reject reparse points and out-of-scope links, preserve
   read-only assets and private writes, and map native errors to the Android
   guest ABI. In particular do not replace `openat` with string-prefix checks.
2. Finish guest libc portability (time-zone conversion, deterministic
   per-session `rand`, errno normalization, and file/stdio semantics).
   Keep guest memory, process and thread identity separate from the host.
3. Build and link the full x64 runner with a matching Dynarmic build, SDL3,
   OpenAL Soft, mpg123, and zlib. Verify fixed-function rendering and audio.
4. On Windows, run the stock, Kiwi, and experimental guest fixtures using
   disposable profiles, including binary-plan transport, saves, close, and
   file-confinement regression tests. Only enable normal Legacy launches
   after those tests pass.

A Windows cross-compile of individual host adapters is not a playable
Windows build and must not change platform claims in the launcher or README.
