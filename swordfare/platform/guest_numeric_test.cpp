#include "guest_numeric.h"

#include "../cpu/guest_machine.h"

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;
using swordfare::platform::dispatch_guest_numeric;
using swordfare::platform::has_guest_numeric_import;

namespace {
using Word = std::uint64_t;
constexpr Word code = 0x10000;
constexpr Word data = 0x20000;
constexpr Word endptr = data + 0x100;
constexpr Word guest_errno = data + 0x110;
constexpr Word gate = GuestMachine::import_begin;
constexpr std::size_t region_size = 0x11000;

template<std::size_t N> Word load(GuestMachine& guest, Word address) {
    std::array<std::uint8_t, N> bytes{};
    if (!guest.read(address, bytes.data(), bytes.size())) return UINT64_MAX;
    Word value = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) value |= Word(bytes[i]) << (i * 8);
    return value;
}

bool input(GuestMachine& guest, std::string_view text) {
    const char zero = 0;
    return guest.write(data, text.data(), text.size()) && guest.write(data + text.size(), &zero, 1);
}

template<class To, class From> To bits(From value) {
    static_assert(sizeof(To) == sizeof(From));
    To result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

int fail(const char* label) {
    std::fprintf(stderr, "Guest numeric failed: %s\n", label);
    return 1;
}
} // namespace

int main() {
    GuestMachine guest;
    constexpr std::array<std::uint8_t, 4> program{0x60, 0x00, 0x1f, 0xd6}; // br x3
    if (!guest.map_region(code, program.size(), {true, false, true}, program.data(), program.size()) ||
        !guest.map_region(data, region_size, {true, true, false}) ||
        !guest.configure_thread(data + region_size) ||
        has_guest_numeric_import("atoi") || dispatch_guest_numeric("atoi", guest, guest_errno))
        return fail("setup or unwanted symbol");

    constexpr std::array<std::string_view, 6> names{
        "strtod", "strtof", "strtol", "strtoll", "strtoul", "strtoull"
    };
    bool host_errno_preserved = true;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (!has_guest_numeric_import(names[i]) || !guest.bind_import(gate + i * 4,
            [name = names[i], &host_errno_preserved](GuestMachine& machine) {
                errno = ENOENT;
                const bool ok = dispatch_guest_numeric(name, machine, guest_errno);
                host_errno_preserved = host_errno_preserved && errno == ENOENT;
                return ok;
            }))
            return fail("bind");
    }
    auto parse = [&](std::size_t name, Word base = 0,
                     Word source = data, Word dest = endptr) {
        return guest.call(code, {source, dest, base, gate + 4 * name});
    };
    const std::array<std::uint8_t, 4> old_error{9, 0, 0, 0};
    if (!guest.write(guest_errno, old_error.data(), old_error.size()) || !input(guest, " -12.5,9"))
        return fail("prepare decimal input");
    if (parse(0).status != CallStatus::returned ||
        guest.read_double_bits(0) != bits<Word>(-12.5) ||
        load<8>(guest, endptr) != data + 6 || load<4>(guest, guest_errno) != 9 ||
        parse(1).status != CallStatus::returned ||
        guest.read_float_bits(0) != bits<std::uint32_t>(-12.5f) ||
        load<8>(guest, endptr) != data + 6)
        return fail("float/double ABI, C decimal point, endptr and guest errno");

    if (!input(guest, " -0x20z") || parse(2).value != static_cast<Word>(-32) ||
        load<8>(guest, endptr) != data + 6 || parse(3, 16).value != static_cast<Word>(-32) ||
        !input(guest, "4294967296!") || parse(4, 10).value != 4294967296ull ||
        load<8>(guest, endptr) != data + 10 ||
        !input(guest, "-1") || parse(5, 0, data, 0).value != UINT64_MAX)
        return fail("64-bit signed/unsigned, explicit and automatic bases, optional endptr");

    if (!input(guest, "word") || parse(0).status != CallStatus::returned ||
        guest.read_double_bits(0) || load<8>(guest, endptr) != data ||
        parse(2, 1).status != CallStatus::returned || load<4>(guest, guest_errno) != 22 ||
        load<8>(guest, endptr) != data)
        return fail("no digits or EINVAL");

    if (!input(guest, "99999999999999999999999999!") ||
        parse(3, 10).value != 0x7fffffffffffffffull || load<4>(guest, guest_errno) != 34 ||
        load<8>(guest, endptr) != data + 26 ||
        !input(guest, "1e+10000") || parse(1).status != CallStatus::returned ||
        !std::isinf(bits<float>(guest.read_float_bits(0))) || load<4>(guest, guest_errno) != 34)
        return fail("integer and float range errors");

    const auto saved_end = load<8>(guest, endptr);
    const char unterminated = '1';
    if (!guest.write(data + region_size - 1, &unterminated, 1) ||
        parse(0, 0, data + region_size - 1).status != CallStatus::import_failed ||
        parse(0, 0, 0).status != CallStatus::import_failed ||
        parse(0, 0, data, code).status != CallStatus::import_failed ||
        load<8>(guest, endptr) != saved_end || !host_errno_preserved)
        return fail("invalid guest pointers and host errno isolation");

    constexpr std::array<char, 64 * 1024> full = [] {
        std::array<char, 64 * 1024> area{};
        for (auto& c : area) c = '1';
        return area;
    }();
    if (!guest.write(data, full.data(), full.size()) ||
        parse(0, 0, data, 0).status != CallStatus::import_failed)
        return fail("64 KiB bounded read");
    std::puts("A64 guest numeric: all six conversions, C locale, LP64/FP registers, endptr, errno, and limits passed");
}
