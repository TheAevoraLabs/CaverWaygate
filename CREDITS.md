# Credits and source provenance

## Horizon

Thanks to the [Horizon Team and contributors](https://github.com/horizon-rust/horizon/graphs/contributors) for the launcher and shared design system. Waygate incorporates code and assets from the supplied horizon-main checkout of [horizon-rust/horizon](https://github.com/horizon-rust/horizon). The checkout did not include a revision identifier.

The following adaptations were made on 2026-12-17.

- [Scenery](vendor/horizon/scenery) comes from launcher/scenery. The sky texture sampler blends the ReLaunch skyline into the sunset and its frosted backdrop. The dependency paths and GPUI Fast version are pinned for this build.
- [Theme](vendor/horizon/horizon-theme) comes from crates/horizon-theme with workspace-only Cargo settings removed.
- [Glass controls](src/horizon.rs) adapt launcher/src/glass_ui.rs, glass_home.rs, glass_home_tabs.rs, blocks.rs, motion.rs and theme.rs for Waygate's state, callbacks, active tab and motion settings.

These components retain the [GNU LGPL v3 or later](vendor/horizon/LICENSE) with the accompanying [GPL text](vendor/horizon/LICENSES/GPL-3.0.txt). See also the [original project notices](vendor/horizon/THIRD_PARTY_NOTICES.md). The launcher uses [GPUI Fast](https://github.com/longbridge/gpui-fast).

Bundled fonts include [Geist](vendor/horizon/horizon-theme/fonts/OFL-Geist.txt), [Bricolage Grotesque](vendor/horizon/horizon-theme/fonts/OFL-BricolageGrotesque.txt) and [Pixelify Sans](vendor/horizon/horizon-theme/fonts/OFL-PixelifySans.txt). The icon sets include [Hugeicons](vendor/horizon/horizon-theme/icons/glass/LICENSE-hugeicons.txt) and [Pixelarticons](vendor/horizon/horizon-theme/icons/pixel/LICENSE-pixelarticons.txt).

## ReLaunch and the community

The ReLaunch skyline and Aevora catalog public key come from CaverEngine's Android launcher resources. The embedded RSA verification key is the PKCS#1 DER representation of the public PEM. Waygate reads the Aevora and Kiwi catalogs. Mod authors retain ownership of their packages, icons and descriptions. They are downloaded independently and are not part of Waygate's license.
