# Legacy input, display and Android identity

- **F10:** cycle internal render resolution 100%, 85%, 70%, 55%. The output
  window and aspect ratio stay unchanged.
- **F12** (or **F11**): toggle SDL borderless fullscreen and return to the
  previous window size on exit. The shortcut does not change image zoom.
- **F4:** open Waygate display settings. Keyboard display changes apply to
  the current session.
- Internal render scaling requires a desktop OpenGL compatibility context
  with MSAA off. Fullscreen works with native GLES too.

Physical SDL touch events carry separate game IDs keyed by touch device
and finger. The runner forwards begin, move, end and cancel without
replaying touch-generated mouse copies. Existing mouse and keyboard
contacts occupy separate IDs. Focus loss, minimization, and view changes
cancel active contacts at their last known coordinates.

## Android 10 compatibility profile

The profile answers Android version 10 / API 29 and ARM64-v8a through the
supported property calls, the native API-level query, and selected
`android.os.Build` / `Build.VERSION` static fields. It calls the device
Waygate Legacy. The tablet flag and display size still represent the
actual Swordfare session. No host identifiers, Android serial, phone
identity, installation ID, Play account, or build fingerprint are
fabricated or forwarded. The recovered store-name and analytics-ID
wrappers return offline and an empty analytics ID, respectively.

### Recovered call audit

The retained 1.4.13 ARM64 binary and IDA reconstruction show the
`ro.arch` property in two CPU-feature paths (IDA sub_5FE374 and
sub_5FE9A8), with special handling for Exynos 9810. The stock game
does not ask for a model, manufacturer, Android ID, or Build fields in
the inspected paths. The additional profile fields are for guest-mod
interoperability, not needed for stock gameplay or to impersonate a
particular phone.

A scan of the recovered `engine/platform/NativeJNI.cpp` found 40 distinct
literal static-method names across stock wrappers and ReCaver additions;
17 have matching Waygate registrations, including the two identity
strings above. The remaining names are not automatically requirements of
a stock Legacy play session:

- Store/review/promo: `checkPromotion`, `consumePurchasesForTesting`,
  `prepareReviewFlow`, `processStoreQueue`, `purchaseStoreProduct`,
  `queueStoreProductFetch`, `startReviewFlow`.
- Account, cloud, and achievements UI: `deleteSnapshot`,
  `initiateGoogleSignIn`, `saveSnapshot`, `showAchievements`.
- Host/overlay workflows: `copyToClipboard`, `currentMod`,
  `onConsoleOutput`, `onFastRunHaptic`, `openDeveloperConsole`, `openURL`,
  `quitApplication`, `showAnalyticsIdPopup`, `showPlatformConsentOptions`,
  `startTextInput`, `stopTextInput`, `switchToBackend`.

The static scan does not cover every optional Android or mod code path.
Unsupported JNI methods remain diagnosable instead of silently simulating
a working online service.

## Fedora verification

Desktop GL switched between 70%/125%, 85%/110%, and native 100%/100%
with correct mapped coordinates and no GL errors. A retained stock ARM64
image and the actual Gesty mod ran 120 frames at 70% render scale and 125%
zoom. The captured render target was 672×378 for a 960×540 drawable,
with six replayed touch events and two simultaneous IDs. The stock native
GLES path separately ran 120 frames at its default size. JNI unit tests
checked API 29, version string 10, ARM64 and absence of private identifiers.
Replay verifies the guest touch path, not any particular physical
touchscreen or trackpad.

## UI sizing

Legacy defaults to a 960×640 design grid on the verified stock ARM64 engine.
This sizes menus and HUD elements independently of render resolution, camera
zoom, and the phone/tablet layout. Run Waygate with `SWORDF_UI_SCALE=stock` to
use the original 480×320 design grid for mods written for mobile dimensions.
`SWORDF_UI_SCALE=desktop` explicitly requests the default. Restart Legacy to
change the preset. Existing Android files are not modified; unsupported and
experimental guest images keep their own UI sizing.

## Session logs

Interactive Legacy uses hybrid logs such as
`22:28:04.521 [I] [Guest/stdio] Resources path set to: resources`.
`Host` identifies the runner, `Guest` is guest standard I/O,
`Android/<tag>` preserves a native Android tag and priority, and
`Syslog` identifies guest syslog messages. This is local output, not an
Android system log buffer or device logcat connection. File writes and
format-to-string APIs are not decorated. RCSP messages retain their exact
wire format on stdout; guest text never enters that stream in managed sessions.

Use `SWORDF_LOG_STYLE=raw` for the original diagnostic format or
`SWORDF_LOG_STYLE=hybrid` to exercise formatted logs in noninteractive smoke tests.
