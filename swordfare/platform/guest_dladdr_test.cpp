// SPDX-License-Identifier: GPL-3.0-only
#include "guest_dladdr.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;
using swordfare::loader::Plan;
using swordfare::platform::GuestDladdr;
#define CHECK(x) do { if (!(x)) { std::cerr << #x << " line " << __LINE__ << '\n'; std::abort(); } } while (0)

namespace {
constexpr GuestMachine::Address code = 0x10000, data = 0x20000;
}

int main() {
    using Word = GuestMachine::Address;
    GuestMachine g;
    constexpr std::uint8_t stub[]{0xe0,0x00,0x1f,0xd6}; // br x7
    CHECK(g.map_region(code,4096,{true,false,true},stub,sizeof(stub)));
    CHECK(g.map_region(data,8192,{true,true,false}));
    CHECK(g.configure_thread(data+8192));

    auto loaded = [&](Word base, std::string name) {
        Plan p{};
        p.base = base;
        p.basename = name;
        p.regions = {{base+0x100,5,std::vector<uint8_t>(0x100)},
                     {base+0x400,6,std::vector<uint8_t>(0x100)}};
        p.exports = {{"my_function",base+0x104,16,2},
                     {"global_object",base+0x450,9,1},
                     {"zero_sized",base+0x190,0,2}};
        for (const auto& seg : p.regions)
            CHECK(g.map_region(seg.address,seg.bytes.size(),{true,bool(seg.flags&2),bool(seg.flags&1)}));
        return p;
    };
    GuestDladdr catalog(g);
    auto stock = loaded(0x30000,"");
    CHECK(catalog.add_mapped_module(stock,"libswordigo.so"));
    const auto plugin = loaded(0x40000,"libapproved.so");
    CHECK(catalog.add_mapped_module(plugin));
    CHECK(!catalog.add_mapped_module(plugin)); // overlap, not real second module
    CHECK(g.bind_import(GuestMachine::import_begin,[&](auto& cpu) { return catalog.dispatch(cpu); }));
    auto call = [&](Word address, Word output = data) {
        return g.call(code,{address,output,0,0,0,0,0,GuestMachine::import_begin});
    };
    auto check_info = [&](Word address, Word base, const char* mod, Word symbol, const char* label) {
        const auto r = call(address);
        CHECK(r.status == CallStatus::returned && r.value == 1);
        std::array<Word,4> info{};
        CHECK(g.read(data,info.data(),sizeof(info)));
        CHECK(info[1] == base && info[3] == symbol);
        std::string text(strlen(mod)+1,'\0');
        CHECK(g.read(info[0],text.data(),text.size()));
        CHECK(strcmp(text.c_str(),mod) == 0);
        CHECK(!g.can_write(info[0],1));
        if (label) {
            text.assign(strlen(label)+1,'\0');
            CHECK(g.read(info[2],text.data(),text.size()) && strcmp(text.c_str(),label) == 0);
            CHECK(!g.can_write(info[2],1));
        } else CHECK(!info[2]);
        return info[0];
    };
    const auto stable = check_info(0x30108,0x30100,"libswordigo.so",0x30104,"my_function");
    CHECK(stable == check_info(0x30113,0x30100,"libswordigo.so",0x30104,"my_function"));
    check_info(0x30114,0x30100,"libswordigo.so",0,nullptr); // end not inclusive
    check_info(0x30190,0x30100,"libswordigo.so",0,nullptr); // zero-size not a match
    check_info(0x40458,0x40100,"libapproved.so",0x40450,"global_object");
    CHECK(call(0x30108,1).status == CallStatus::import_failed);
    const Word poison = 0xfeedface;
    CHECK(g.write(data,&poison,sizeof(poison)));
    for (const auto address : {Word(0),Word(0x30300),code,data,GuestMachine::import_begin,stable}) {
        const auto r = call(address);
        CHECK(r.status == CallStatus::returned && !r.value);
        Word preserved;
        CHECK(g.read(data,&preserved,sizeof(preserved)) && preserved == poison);
    }
    std::cout << "Guest ARM64 dladdr module, symbol, stable read-only names and rejection tests passed\n";
}
