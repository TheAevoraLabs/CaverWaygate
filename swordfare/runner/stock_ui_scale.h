// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "swordfare/loader/plan.h"

#include <algorithm>
#include <array>

namespace swordfare::runner {

// Apply only to the verified ARM64 1.4.13-49 image before mapping the guest.
// The stock resize routine still owns all viewport, layout and touch math.
// This changes its design grid, not the viewport or the tablet device flag.
inline bool apply_stock_desktop_ui_grid(loader::Plan& image) {
    if (image.experimental || image.basename!="libswordigo.so" ||
        image.stock_sha256!="c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d" ||
        image.stock_build_id!="e873fdc863ac0e1f90db78fcc385f1168893a443" ||
        image.stock_file_size!=6588008) return false;
    using Word=std::uint32_t;
    constexpr auto name="Java_com_touchfoo_swordigo_Native_setApplicationViewSize";
    const auto match=[](const loader::PlanExport& e) { return e.type==2 && e.name==name; };
    const auto entry=std::find_if(image.exports.begin(),image.exports.end(),match);
    if (entry==image.exports.end() || std::count_if(image.exports.begin(),image.exports.end(),match)!=1 ||
        entry->address<image.base || entry->address-image.base!=0x508764 ||
        entry->size<0x15c) return false;
    // Both loads are MOVZ W8, #upper16, LSL #16. Validate the whole sequence
    // through the scale selection before changing either operand.
    constexpr std::array<Word,18> stock{{
        0x52a87408,0xb0000a57,0xb0000a59,0x911dc339,0x1e270104,0x52a87e08,
        0x1e270106,0xf9438268,0x2a1f03e1,0x2d010f22,0x1e241864,0x91008100,
        0x1e261847,0x1e241845,0x1e2620a0,0x2f00e405,0x1e2c1006,0x1e244ce4
    }};
    const auto start=entry->address+0x110;
    for (auto& region:image.regions) {
        if ((region.flags&5)!=5 || start<region.address) continue;
        const auto offset=start-region.address;
        if (offset>region.bytes.size() || region.bytes.size()-offset<stock.size()*4) continue;
        auto* bytes=region.bytes.data()+offset;
        for (std::size_t i=0;i<stock.size();++i)
            for (unsigned j=0;j<4;++j)
                if (bytes[i*4+j]!=static_cast<std::uint8_t>(stock[i]>>(j*8))) return false;
        const auto set=[bytes](unsigned i,Word instruction) {
            for (unsigned j=0;j<4;++j) bytes[i*4+j]=static_cast<std::uint8_t>(instruction>>(j*8));
        };
        set(0,0x52a88408); // 640.0f = 0x44200000
        set(5,0x52a88e08); // 960.0f = 0x44700000
        return true;
    }
    return false;
}

} // namespace swordfare::runner
