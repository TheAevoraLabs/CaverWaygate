// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string_view>
namespace swordfare::android::device {
// A local compatibility profile, not a real Android device or a credential.
inline constexpr int sdk=29;
inline constexpr std::string_view sdk_string="29",release="10", abi="arm64-v8a";
inline constexpr std::string_view brand="Waygate", model="Waygate Legacy", device="swordfare";
inline constexpr std::string_view property(std::string_view key) {
    if (key=="ro.arch") return "arm64"; // selects the stock non-Exynos CPU path
    if (key=="ro.build.version.sdk") return sdk_string;
    if (key=="ro.build.version.release") return release;
    if (key=="ro.build.version.codename") return "REL";
    if (key=="ro.product.cpu.abi" || key=="ro.product.cpu.abilist" || key=="ro.product.cpu.abilist64") return abi;
    if (key=="ro.product.brand" || key=="ro.product.manufacturer") return brand;
    if (key=="ro.product.model") return model;
    if (key=="ro.product.device" || key=="ro.product.name" || key=="ro.hardware") return device;
    return {};
}
}
