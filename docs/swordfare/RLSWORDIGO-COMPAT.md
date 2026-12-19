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

The 13 previously missing imports are implemented: the three
`pthread_attr_*` functions, `pthread_create`, the three read/write lock
operations, `dladdr`, `openlog`/`closelog`/`syslog`, `sscanf`, and
`vasprintf`. Legacy runs up to eight cooperative guest workers with separate
AArch64 register state, mapped stacks, TLS, errno, and thread-specific
destructors. Workers share guest memory and use the runner's single host
thread. This is not Android's full pthread scheduler: custom stack
addresses, real-time scheduling, and guest network/syscall passthrough are
not supported. Log messages go only to the session log. `dladdr` reports
loaded guest modules and defined symbols rather than host addresses.
Missing strong imports still stop the link transaction.

An NDK ARM64 fixture exercises all 13 imports together, including a reader
blocked by a writer, guest callbacks, join/detach, two destructor passes,
thread-local errno, a guest-allocated formatted string, and module lookup:

```sh
ANDROID_NDK_HOME=/path/to/ndk bash swordfare/platform/test-mod-runtime-local.sh \
  RUNNER PREFLIGHT STOCK_ELF RESOURCES_DIR
```

The unchanged installed RLSwordigo module initialized through both local
Fedora Waygate Debug and Release, reached the menu, rendered 120 frames and
shut down. A separate replay on the default desktop compatibility renderer
loaded the disposable Cairnwood Village save, sent eight touch events and
rendered 560 frames through shutdown. It used the existing instance asset
roots; the runner recorded 15 reads served by a mod overlay.

**Remaining gap:** RLSwordigo's hardcoded Kiwi private mod path is not
mapped to Waygate's instance mod files. The mod starts with inventory
defaults, cannot open `armory.toml` through that path, and cannot persist its
`.rd` inventory there. Feedback submission was not exercised. Do not read
this as complete Kiwi feature or save compatibility; native Windows was
not tested. No user save or installed mod was modified.

## Desktop text input

Legacy handles the original Android `startTextInput(String)` and
`stopTextInput()` JNI methods. SDL committed text runs through the game's
existing native text-change callback; Enter invokes its native Done action.
If the stock name dialog remains open, click **Set name** to save or
**Cancel** to discard. The game's own font and field rules still decide
which characters and lengths it accepts. The bridge uses a scoped guest
UTF buffer because the audited stock callback copies but does not release
the JNI UTF chars.

A Fedora replay on the unchanged RLSwordigo module opened **Set name**,
edited the value using select-all and Backspace, sent Enter, and clicked
**Set name**. The new value persisted in a disposable save. Reopening and
cancelling with a different draft left the saved name unchanged.
