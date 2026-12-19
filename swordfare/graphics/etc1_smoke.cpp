// SPDX-License-Identifier: GPL-3.0-only
#include "Etc1.h"
#include <array>
#include <climits>
#include <cstdio>

using swordfare::graphics::DecodeEtc1Rgba;

int main() {
    std::vector<std::uint8_t> v;
    const std::array<std::uint8_t,8> flat{0x88,0x88,0x88,0,0,0,0,0};
    if (!DecodeEtc1Rgba(flat.data(),flat.size(),4,4,v) || v.size()!=64) return 1;
    for (unsigned i=0;i<v.size();++i)
        if (v[i]!=(i%4==3 ? 255 : 138)) return 2;

    // top subblock 0x10, bottom 0xe0; index 3 at x=1,y=3,
    // index 1 at x=2,y=0, index 2 at x=3,y=1.
    const std::array<std::uint8_t,8> flipped{0x1e,0x1e,0x1e,1,0x20,0x80,0x01,0x80};
    if (!DecodeEtc1Rgba(flipped.data(),flipped.size(),4,4,v)) return 3;
    const auto red=[&](unsigned x,unsigned y,unsigned stride){return v[(y*stride+x)*4];};
    if (red(0,0,4)!=19 || red(0,2,4)!=240 || red(1,3,4)!=230 ||
        red(2,0,4)!=25 || red(3,1,4)!=15) return 4;
    const std::array<std::uint8_t,8> diff{0x86,0x83,0x81,2,0,0,0,0};
    if (!DecodeEtc1Rgba(diff.data(),diff.size(),4,4,v) ||
        v[0]!=134 || v[8]!=117 || v[9]!=158 || v[10]!=142) return 5;
    auto malformed=diff;
    malformed[0]=0x04;
    const auto old=v;
    if (DecodeEtc1Rgba(malformed.data(),malformed.size(),4,4,v) ||
        DecodeEtc1Rgba(diff.data(),7,4,4,v) ||
        DecodeEtc1Rgba(diff.data(),8,INT_MAX,INT_MAX,v) || v!=old) return 6;
    std::array<std::uint8_t,16> padded{};
    std::copy(flat.begin(),flat.end(),padded.begin());
    std::copy(flipped.begin(),flipped.end(),padded.begin()+8);
    if (!DecodeEtc1Rgba(padded.data(),padded.size(),5,3,v) || v.size()!=60 ||
        red(3,2,5)!=138 || red(4,2,5)!=240) return 7;
    std::puts("ETC1 smoke passed: modes, selector planes, padding and malformed inputs");
}
