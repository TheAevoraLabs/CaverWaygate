#include "swordfare/cpu/guest_machine.h"
#include "swordfare/platform/bionic.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

int main() {
    using namespace swordfare;
    using Word = std::uint64_t;
    constexpr Word code = 0x10000, arena = 0x20000, stack = 0x30000;
    constexpr std::size_t bytes = 4096;
    cpu::GuestMachine guest;
    // br x7 preserves the test entry's link register.
    const std::uint8_t trampoline[] = {0xe0, 0x00, 0x1f, 0xd6};
    assert(guest.map_region(code, sizeof(trampoline), {true, false, true}, trampoline, sizeof(trampoline)));
    assert(guest.map_region(arena, bytes, {true, true, false}));
    assert(guest.map_region(stack, bytes, {true, true, false}));
    assert(guest.configure_thread(stack + bytes));
    platform::Bionic bionic(guest, arena, bytes);
    auto try_call = [&](std::string_view name, Word a = 0, Word b = 0, Word c = 0, Word d = 0, Word e = 0) {
        static Word gate = cpu::GuestMachine::import_begin;
        const Word current = gate;
        gate += 4;
        assert(bionic.bind(name, current));
        return guest.call(code, {a, b, c, d, e, 0, 0, current});
    };
    auto call = [&](std::string_view name, Word a = 0, Word b = 0, Word c = 0, Word d = 0) {
        const cpu::CallResult out = try_call(name, a, b, c, d);
        assert(out.status == cpu::CallStatus::returned);
        return out.value;
    };
    const Word data = call("malloc", 64);
    assert(data >= arena + 16 && !(data & 15));
    const char hello[] = "Needle";
    assert(guest.write(data, hello, sizeof(hello)));
    assert(call("strlen", data) == 6);
    assert(call("__strlen_chk", data, 7) == 6);
    assert(try_call("__strlen_chk", data, 6).status == cpu::CallStatus::import_failed);
    assert(call("strchr", data, 'd') == data + 3);
    assert(call("strrchr", data, 'e') == data + 5);
    assert(call("memmove", data + 1, data, sizeof(hello)) == data + 1);
    const Word copy = call("strdup", data + 1);
    assert(call("strcmp", data + 1, copy) == 0);
    assert(call("strstr", data, copy) == data + 1);
    assert(call("strcspn", data, copy) == 0);
    assert(try_call("__memcpy_chk", copy, data, 8, 7).status == cpu::CallStatus::import_failed);
    assert(call("__strncpy_chk", data + 32, copy, 16, 32) == data + 32);
    assert(try_call("__strncpy_chk2",data+32,copy,16,32,7).status==cpu::CallStatus::returned);
    assert(try_call("__strncpy_chk2",data+32,copy,16,32,6).status==cpu::CallStatus::import_failed);
    assert(try_call("__strncpy_chk2",data+32,copy,33,32,7).status==cpu::CallStatus::import_failed);
    assert(call("strlen", data + 32) == 6);
    assert(call("memchr", data + 39, 0, 9) == data + 39);
    const Word bigger = call("realloc", copy, 128);
    assert(bigger && call("strcmp", data + 1, bigger) == 0);
    assert(try_call("free", copy).status == cpu::CallStatus::import_failed);
    call("free", bigger);
    call("free", data);
    const Word again = call("calloc", 8, 8);
    assert(again == data && call("strlen", again) == 0);
    assert(call("posix_memalign", again, 64, 24) == 0);
    std::array<std::uint8_t, 8> address{};
    assert(guest.read(again, address.data(), address.size()));
    Word aligned = 0;
    for (std::size_t i = 0; i < address.size(); ++i) aligned |= Word(address[i]) << (8*i);
    assert(aligned && !(aligned & 63));
    assert(call("posix_memalign", again, 23, 24) == 22);
    assert(call("calloc", ~Word{0}, 2) == 0);
    const Word errno_cell = call("__errno");
    std::array<std::uint8_t, 4> error{};
    assert(errno_cell == arena && guest.read(errno_cell, error.data(), error.size()));
    assert((error == std::array<std::uint8_t, 4>{12,0,0,0}));
    assert(!bionic.bind("stdin", cpu::GuestMachine::import_end - 4));
    assert(try_call("memset", arena - 16, 0, 4).status == cpu::CallStatus::import_failed);
    call("free", aligned);
    call("free", again);
    // The reported usable capacity matches the live allocation extent.
    // Exercise the full valid extent without altering a neighboring object.
    const Word small=call("malloc",456);
    const Word guard=call("malloc",32);
    assert(call("malloc_usable_size",small)==512 && guard>=small+512);
    assert(call("memset",guard,0x5a,32)==guard);
    assert(call("memset",small,0x29,call("malloc_usable_size",small))==small);
    assert(call("memchr",guard,0x29,32)==0);
    call("free",small);
    const Word recycled=call("calloc",1,456);
    assert(recycled==small && call("malloc_usable_size",recycled)==512);
    assert(call("memchr",recycled,0x29,512)==0);
    call("free",recycled);
    call("free",guard);
    // Alternating live neighbors prevent coalescing until their release.
    std::vector<Word> narrow, anchors;
    for (unsigned i=0;i<64;++i) {
        narrow.push_back(call("malloc",3));
        anchors.push_back(call("malloc",17));
        assert(narrow.back() && anchors.back());
    }
    for (const auto address:narrow) call("free",address);
    const Word large=call("malloc",512);
    assert(large && !(large&15));
    call("free",large);
    for (const auto address:anchors) call("free",address);
    const Word full=call("malloc",bytes-16);
    assert(full==arena+16);
    assert(call("malloc",1)==0);
    call("free",full);
    const Word zero=call("calloc",32,1);
    assert(zero==arena+16 && call("strlen",zero)==0);
    std::cout << "Bionic ownership, fragmentation, alignment and fortify tests passed\n";
}
