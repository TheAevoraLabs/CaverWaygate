# Legacy desktop controls

The Linux `waygate` executable launches `swordfare-runner` as a separate
process for Legacy sessions. The runner owns SDL3, the guest and SRE.
SRE's runtime sources are compiled into that runner; there is no
`libsre.so` embedded in the launcher. The SDK's `libsre_starter.so` is an
optional ARM64 example mod. These controls do not install a guest mod or
hook, and do not alter the original ELF or Nightly/Light.

| Action | Keyboard | SDL gamepad positions |
|---|---|---|
| Move | A / D; Left / Right aliases | D-pad Left / Right |
| Jump | Space; Up alias | South (Xbox A) |
| Attack | J | West (Xbox X) |
| Cast equipped spell | L | East (Xbox B) |
| Interact | E / K | North (Xbox Y) |
| Open spell picker | Q | Right shoulder |
| Healing potion | C | Left shoulder |
| Pause / game menu | Esc / P | Start |
| Choose unlocked spell | 1–4 or Numpad 1–4 | Use the game's picker |

The 2D defaults come from ReCaver's `engine/caver/input/default_controls.dat`.
Legacy keeps its previous arrow aliases and window shortcuts: F4 Waygate
display settings, F10 render scale, F12 fullscreen (F11 also works). Enter also calls
the stock cinematic skip path when appropriate. Pointer/touch controls,
the in-game keyboard and existing native back behavior remain separate.
The 2D ReCaver runtime already uses left mouse as a pointer/touch event;
Legacy does not turn UI mouse clicks into attacks. No shared rebinding
configuration, ReCaver 3D movement/console, mod-specific buttons, or full
desktop modal navigation is claimed. Slots 5 and 6 remain reserved.

## Touch HUD

Legacy starts in desktop mode. During live gameplay, only the six touch
button sprites are hidden. A gameplay pointer/touch press switches back
to the game's own visibility. A mapped desktop action switches back to
desktop mode after all pointers are released. Menu clicks, focus, text entry,
modal screens, and cinematics do not force a visibility change.

This uses the narrow stock setter identified by Gesty, not its engine
detours or its broader overlay setter. The runner resolves the current
overlay from the active stock scene view, checks its controller delegate
and all six button types, and calls the setter around the draw only. The
original button state is restored after drawing when the same overlay
is still live. Incomplete or already-customized HUD state is left alone.
Health, mana, the skill picker, and context prompts stay stock. No Gesty
dependency, guest code patch, save change, or C ABI behavior change.

Build 49 references: `GameSceneView::InitWithSceneController` (0x429b30),
`GameViewController::BackgroundLoad` (0x42d998),
`GameOverlayView::SetControlButtonsInvisible` (0x48cf58), and
`GUIButton::DrawRect` (0x51e240). The setter affects the six button
draw flags; it does not replace the game's hit testing.

## Guest evidence

Only the verified ARM64 build 49 layout is enabled. Entry addresses and
vtables come from its verified ELF export index, not fixed runtime addresses.
IDA `GUIWindow::mainWindow` (0x529e3c), `SetRootViewController` (0x529f18),
`PresentModalView` (0x52aecc), and
`GUINavigationController::SetCurrentViewController` (0x522890) establish the
live controller and modal guards. `GameViewController::GameControlButtonDown`
(0x432ef4) and `GameControlButtonUp` (0x4332b4) drive the same native delegate
chain as the game. Loading, unfocused windows, text entry, and modal scenes
do not accept new movement. Releases go only to the matching live scene
controller; cancellation does not use a potion or cast a held action.
Multiple physical keys or controllers can hold one action independently.

E/K asks the stock component manager for live portal/dialogue candidates;
it sends one original button: 10 for an active portal, 11 for an active
talk bubble, otherwise 5 for normal use/pickup. The original controller
owns all three operations (IDA `GameSceneController::GameControlButtonDown`,
0x427d70). Number keys use the real picker and its existing unlocked slots
(IDA `SkillPickerView::MenuItemSlotSelected`, 0x4d66f8). The guest handles
selection and shared-pointer ownership; Legacy does not write skill state
or enable locked spells.

## Qualification

The standalone SDL binding test verifies mapped keys, alias ownership,
device removal, repeat/stale releases and cancellation. Fedora keyboard
replays use a disposable profile with the unchanged Kiwi ARM64 mod.
The existing `--menu-smoke` diagnostic accepts `key-down <SDL key name>`
and `key-up <SDL key name>` rows in `SWORDF_SMOKE_KEYS` and reports which
guest buttons received presses. Regular Waygate sessions ignore that
diagnostic input. Real gamepad hardware and native Windows are not
qualified by the Fedora keyboard replay.
