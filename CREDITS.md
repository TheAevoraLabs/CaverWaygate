# Credits and source provenance

## Horizon

Thanks to the [Horizon Team and contributors](https://github.com/horizon-rust/horizon/graphs/contributors) for the launcher and shared design system. Waygate incorporates code and assets from the supplied horizon-main checkout of [horizon-rust/horizon](https://github.com/horizon-rust/horizon). The checkout did not include a revision identifier.

The following adaptations were made on 2026-12-17.

- [Scenery](vendor/horizon/scenery) comes from launcher/scenery. Waygate uses its backdrop blur and glass plates with the Waygate dusk artwork. The dependency paths and GPUI Fast version are pinned for this build.
- [Theme](vendor/horizon/horizon-theme) comes from crates/horizon-theme with workspace-only Cargo settings removed.
- [Theme adapter](src/horizon.rs) uses Horizon’s glass colors and icons for Waygate’s controls.

These components retain the [GNU LGPL v3 or later](vendor/horizon/LICENSE) with the accompanying [GPL text](vendor/horizon/LICENSES/GPL-3.0.txt). See also the [original project notices](vendor/horizon/THIRD_PARTY_NOTICES.md). The launcher uses [GPUI Fast](https://github.com/longbridge/gpui-fast).

Bundled fonts include [Geist](vendor/horizon/horizon-theme/fonts/OFL-Geist.txt), [Bricolage Grotesque](vendor/horizon/horizon-theme/fonts/OFL-BricolageGrotesque.txt) and [Pixelify Sans](vendor/horizon/horizon-theme/fonts/OFL-PixelifySans.txt). The icon sets include [Hugeicons](vendor/horizon/horizon-theme/icons/glass/LICENSE-hugeicons.txt) and [Pixelarticons](vendor/horizon/horizon-theme/icons/pixel/LICENSE-pixelarticons.txt).

## ReLaunch and the community

The Waygate dusk image is a crop and color grade of ReLaunch’s skyline from CaverEngine’s Android launcher resources. The square Swordigo profile icon is Touch Foo’s original Android app icon. The Aevora catalog public key comes from CaverEngine’s Android launcher resources. The embedded RSA verification key is the PKCS#1 DER representation of the public PEM. Waygate reads the Aevora and Kiwi catalogs. Mod authors retain ownership of their packages, icons and descriptions. They are downloaded independently and are not part of Waygate's license.

## Windows backend

The vendored gpui-fast-windows 0.1.15 retains its Apache 2.0 license.
Waygate makes Direct Manipulation optional and embeds generated HLSL in
Debug and cross builds. Native Windows Release builds retain FXC compilation.
