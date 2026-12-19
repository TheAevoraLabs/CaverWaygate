# Legacy offline Game Over

SwordfareNeo's SRE 1.4.13 recovery handled Game Over separately from the
ad bridge. That distinction still matters: the stock ARM64 build inlines
the ad branch in both GameOverViewController::Update (0x424b34) and
GameOverViewDidContinue (0x424d08). Patching the standalone ShowAdMaybe
(0x424c38) alone misses both. The Java bridge declining to show an ad also
does not advance the Game Over screen.

The Legacy runner uses the verified build 49 layout and ELF exports to
identify the current Game Over controller, its live owned view, the expected
navigation and view delegates, and an initialized profile. It marks only
that controller's ad attempt handled, leaving manual Continue intact. If
the player hasn't continued when the stock 4.5-second timer expires, the
runner invokes the original continuation after Native.updateApplication has
returned. The stock function owns respawn, transition and its one-shot guard.
No guest code bytes are patched, and no object pointers survive between
frames. Nightly, Light, and Android distribution builds are not affected.

Menu smoke reports `stock_death_ads_skipped` and
`stock_death_auto_continues`. On Fedora, test using an isolated profile and
a copied stock scene whose on-load Lua sets the hero's health to zero
through `Health.SetCurrentHealth`. The unpatched runner reached the offline
ad bridge and stayed on Game Over without input. The fixed runner skipped
the death ad and returned to the live scene.

The stock Game Over view only accepts a touch end with a nonzero tap count.
Legacy now carries Android's tap candidate through release (70 px maximum
travel from the initial point, two seconds maximum hold); drags, long
presses and cancellations don't count.
