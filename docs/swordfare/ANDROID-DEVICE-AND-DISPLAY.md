# Legacy input, display and Android identity

- **F10:** cycle internal render resolution 100%, 85%, 70%, 55%. The output
  window and aspect ratio stay unchanged.
- **F12:** cycle the final image zoom 100%, 110%, 125%. This is centered
  display zoom, not a modification to Swordigo's camera or gameplay.
  Mouse and touch coordinates follow the visible image.
- **F11** still toggles fullscreen. **F4** still opens Waygate display
  settings. F10/F12 take effect immediately and are session-local.
- Scaling and zoom require a desktop OpenGL compatibility context with
  MSAA off. Native GLES remains usable at its normal drawable size.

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
