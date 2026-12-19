// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace swordfare::graphics {

// Decodes the ETC1 RGB8 payload (not a PKM container). Padded block
// texels outside the requested image dimensions are discarded.
inline bool DecodeEtc1Rgba(const std::uint8_t* bytes, std::size_t size,
                          int width, int height, std::vector<std::uint8_t>& out) {
    constexpr std::size_t limit = 64u * 1024u * 1024u;
    if (!bytes || width <= 0 || height <= 0) return false;
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    if (w > limit / 4 / h) return false;
    const std::size_t cols = (w + 3) / 4, rows = (h + 3) / 4;
    if (size != cols * rows * 8) return false;

    // Khronos ETC1 bit layout and intensity modifier tables.
    constexpr int modifiers[8][4] = {
        {2, 8, -2, -8}, {5, 17, -5, -17}, {9, 29, -9, -29}, {13, 42, -13, -42},
        {18, 60, -18, -60}, {24, 80, -24, -80}, {33, 106, -33, -106}, {47, 183, -47, -183},
    };
    std::vector<std::uint8_t> decoded(w * h * 4);
    for (std::size_t by = 0; by < rows; ++by) {
        for (std::size_t bx = 0; bx < cols; ++bx, bytes += 8) {
            int base[2][3];
            const bool differential = (bytes[3] & 2) != 0;
            const bool flip = (bytes[3] & 1) != 0;
            for (int c = 0; c < 3; ++c) {
                if (differential) {
                    const int first = bytes[c] >> 3;
                    const int raw_delta = bytes[c] & 7;
                    const int second = first + (raw_delta >= 4 ? raw_delta - 8 : raw_delta);
                    if (second < 0 || second > 31) return false; // not an ETC1 block
                    base[0][c] = (first << 3) | (first >> 2);
                    base[1][c] = (second << 3) | (second >> 2);
                } else {
                    base[0][c] = (bytes[c] >> 4) * 17;
                    base[1][c] = (bytes[c] & 15) * 17;
                }
            }
            const int tables[2] = {bytes[3] >> 5, (bytes[3] >> 2) & 7};
            const unsigned low = unsigned(bytes[6]) << 8 | bytes[7];
            const unsigned high = unsigned(bytes[4]) << 8 | bytes[5];
            for (unsigned y = 0; y < 4 && by * 4 + y < h; ++y) {
                for (unsigned x = 0; x < 4 && bx * 4 + x < w; ++x) {
                    const auto sub = (flip ? y : x) / 2;
                    const auto bit = x * 4 + y;
                    const auto index = ((low >> bit) & 1) | (((high >> bit) & 1) << 1);
                    const int modifier = modifiers[tables[sub]][index];
                    auto* pixel = &decoded[((by * 4 + y) * w + bx * 4 + x) * 4];
                    for (unsigned c = 0; c < 3; ++c)
                        pixel[c] = static_cast<std::uint8_t>(std::clamp(base[sub][c] + modifier, 0, 255));
                    pixel[3] = 255;
                }
            }
        }
    }
    out.swap(decoded);
    return true;
}
}
