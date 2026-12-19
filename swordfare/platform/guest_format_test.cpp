#include "swordfare/platform/guest_format.h"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

using swordfare::platform::GuestFormat;
using swordfare::cpu::GuestMachine;
using swordfare::cpu::CallStatus;
#define CHECK(x) do { if (!(x)) { std::cerr << #x << " line " << __LINE__ << '\n'; std::abort(); } } while (0)

int main() {
    using Word = GuestMachine::Address;
    constexpr Word code = 0x10000, data = 0x20000;
    GuestMachine g;
    CHECK(g.map_region(data, 0x8000, {true,true,false}));
    CHECK(g.configure_thread(data + 0x7000));
    auto word = [&](Word addr, Word value, unsigned n = 8) {
        std::array<uint8_t, 8> bytes{};
        for (unsigned i = 0; i < n; ++i) bytes[i] = static_cast<uint8_t>(value >> (8*i));
        CHECK(g.write(addr, bytes.data(), n));
    };
    auto put = [&](Word addr, const std::string& s) { CHECK(g.write(addr, s.c_str(), s.size() + 1)); return addr; };
    auto expect = [&](Word addr, const std::string& s) {
        std::string value(s.size()+1, '\0');
        CHECK(g.read(addr, value.data(), value.size()));
        CHECK(value == s + '\0');
    };
    auto fp = [](double d) { Word value; std::memcpy(&value, &d, sizeof(d)); return value; };
    auto error = [&](uint32_t expected) { uint32_t value; CHECK(g.read(data, &value, sizeof(value)) && value == expected); };
    std::string collected;
    Word received = 100;
    GuestFormat fmt(g, data, [&](Word stream, std::string_view bytes) {
        received = stream;
        collected += bytes;
        return true;
    });
    const std::array<const char*,9> names{{
        "snprintf","vsnprintf","printf","fprintf","vfprintf",
        "__vsprintf_chk","__sprintf_chk","__vsnprintf_chk","__snprintf_chk",
    }};
    std::array<uint8_t, 4096> instructions{};
    for (size_t i = 0; i < names.size(); ++i) {
        const auto cb = fmt.dispatch(names[i]);
        const auto gate = GuestMachine::import_begin + i*4;
        CHECK(cb && g.bind_import(gate, *cb));
        constexpr uint32_t ops[] = {
            0xf90003e6, // str x6,[sp] (known overflow argument)
            0x9e6700a0, // fmov d0,x5
            0x58000050, // ldr x16,8
            0xd61f0200, // br x16
        };
        std::memcpy(instructions.data() + i*24, ops, sizeof(ops));
        std::memcpy(instructions.data() + i*24 + sizeof(ops), &gate, sizeof(gate));
    }
    CHECK(g.map_region(code, instructions.size(), {true,false,true}, instructions.data(), instructions.size()));
    auto call = [&](unsigned i, std::array<Word,8> args) {
        const auto r = g.call(code + i*24, args);
        CHECK(r.status == CallStatus::returned);
        return static_cast<int64_t>(r.value);
    };
    constexpr Word out = data + 32, format = data + 0x1000, arg = data + 0x2000;
    CHECK(call(0,{out,32,put(format,"%s %.*f"),put(arg,"scale"),2,fp(8.625)}) == 10);
    expect(out,"scale 8.62");
    CHECK(call(0,{out,5,put(format,"%s %d"),put(arg,"sword"),17}) == 8);
    expect(out,"swor");
    CHECK(call(0,{0,0,put(format,"%jd:%#x:%p"),Word(-5),0xab,0x1234}) == 14);
    CHECK(call(0,{out,32,put(format,"%d %d %d %d %d %d"),1,2,3,4,5}) == 11);
    expect(out,"1 2 3 4 5 4");
    CHECK(call(0,{out,32,put(format,"%*.*s|%hhd"),Word(-5),2,put(arg,"blade"),255}) == 8);
    expect(out,"bl   |-1");

    constexpr Word va = data+0x3100, gr = data+0x3200, vr = data+0x3300, stack = data+0x3400;
    word(va,stack); word(va+8,gr); word(va+16,vr);
    word(va+24,Word(-16),4); word(va+28,Word(-16),4);
    word(gr-16,put(arg,"saved")); word(gr-8,81); word(vr-16,fp(3.5)); word(stack,17);
    CHECK(call(1,{out,64,put(format,"%s:%d:%.1f:%u"),va}) == 15);
    expect(out,"saved:81:3.5:17");
    CHECK(call(4,{0x290010b8,put(format,"%s"),va}) == 5);
    CHECK(collected == "saved" && received == 0x290010b8);
    CHECK(call(3,{0x29001150,put(format,"%c:%d"),'x',42}) == 4);
    CHECK(collected == "savedx:42" && received == 0x29001150);
    CHECK(call(2,{put(format,"%%:%s"),put(arg,"ok")}) == 4);
    CHECK(collected == "savedx:42%:ok" && received == 0);

    put(out,"preserved");
    CHECK(call(0,{out,32,put(format,"prefix%n"),out}) == -1);
    error(EINVAL); expect(out,"preserved");
    CHECK(call(0,{out,32,put(format,"%*d"),5000,4}) == -1); error(EOVERFLOW);
    CHECK(call(0,{out,32,put(format,"%s"),1}) == -1); error(EFAULT);
    CHECK(call(0,{out,32,put(format,"%.0s"),1}) == 0); expect(out,"");
    CHECK(call(0,{out,32,put(format,"%2$d"),3,4}) == -1); error(EINVAL);
    CHECK(call(1,{out,64,put(format,"%s"),1}) == -1); error(EFAULT);
    put(arg,"saved");
    CHECK(call(5,{out,0,16,put(format,"%s:%d:%.1f:%u"),va}) == 15);
    expect(out,"saved:81:3.5:17");
    CHECK(call(5,{out,0,Word(-1),put(format,"%s"),va}) == 5);
    expect(out,"saved");
    CHECK(call(6,{out,0,16,put(format,"%lld"),Word(-90)}) == 3);
    expect(out,"-90");
    CHECK(call(7,{out,4,0,16,put(format,"%s"),va}) == 5);
    expect(out,"sav");
    CHECK(call(8,{out,4,0,16,put(format,"%d"),80000}) == 5);
    expect(out,"800");

    put(out,"untouched");
    auto check_fatal = [&](unsigned i, std::array<Word,8> args) {
        const auto r = g.call(code + i*24, args);
        CHECK(r.status == CallStatus::import_failed);
        expect(out,"untouched");
    };
    check_fatal(5,{out,0,5,put(format,"%s"),va}); // no room for NUL
    check_fatal(5,{out,0,0,put(format,""),va});
    check_fatal(7,{out,17,0,16,put(format,"%s"),va});
    CHECK(!fmt.dispatch("vsprintf"));
    std::cout << "Guest ARM64 fixed/variadic register/stack printf, snprintf and rejection tests passed\n";
}
