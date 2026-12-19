# RLSwordigo on Legacy

Waygate's Legacy launch path validates the installed mod manifest and selects
the Android ARM64 ELF independently of the desktop rider. A mod with
`libraries/arm64-v8a/librlswordigo.so` does not need a root-level Linux
library to launch on Legacy. Nightly and Light still validate their native
desktop entry separately.

Swordfare recognizes guest `libEGL.so` and `libGLESv1_CM.so` dependencies.
Its `eglGetProcAddress` exposes the supported ARM64 GLES entry points,
including core and OES framebuffer aliases. It does not return host function
pointers. Guest framebuffer zero maps to the engine's active canvas, and
framebuffer readback validates guest memory. This is not a full EGL API.

On Fedora, both Debug and Release Waygate selected the installed ARM64
module in a disposable copy of the RLSwordigo profile. An independent ARM64
fixture linked against both graphics library names, initialized a texture,
read back the expected bytes, restored the active canvas, and returned
control for 120 stock frames and clean shutdown. To repeat the fixture:

```sh
bash swordfare/graphics/test-mod-egl-local.sh RUNNER PREFLIGHT STOCK_ELF RESOURCES_DIR
```

The installed RLSwordigo build itself is **not playable on Legacy yet**.
Both Waygate builds reached strict linking and stopped before mod
initialization with these 13 unresolved names:

- Thread attributes and creation: `pthread_attr_destroy`, `pthread_attr_init`,
  `pthread_attr_setdetachstate`, `pthread_create`.
- Reader/writer locks: `pthread_rwlock_rdlock`, `pthread_rwlock_unlock`,
  `pthread_rwlock_wrlock`.
- Library introspection: `dladdr`.
- Logging: `closelog`, `openlog`, `syslog`.
- Formatted input and allocation: `sscanf`, `vasprintf`.

Missing strong imports still stop the transaction. This list establishes the
next link milestone, not that all runtime paths will work afterward. Resolve
these against the guest ABI; do not substitute host pointers or forward
arbitrary guest syscalls. Re-test the installed, unchanged mod before claiming
RLSwordigo compatibility.
