#include "guest_math.h"

#include "../cpu/guest_machine.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;
using swordfare::platform::dispatch_guest_math;
using swordfare::platform::has_guest_math_import;

namespace {

template<class To, class From> To bits(From from) {
    static_assert(sizeof(To) == sizeof(From));
    To result;
    std::memcpy(&result, &from, sizeof(result));
    return result;
}

std::uint32_t read32(GuestMachine& guest, std::uint64_t address) {
    std::array<std::uint8_t, 4> bytes{};
    if (!guest.read(address, bytes.data(), bytes.size())) return UINT32_MAX;
    std::uint32_t result = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i)
        result |= std::uint32_t(bytes[i]) << (8 * i);
    return result;
}

struct TestCase { const char* name; float x; float y; float expected; };

int fail(const char* what) {
    std::fprintf(stderr, "Guest math failed: %s\n", what);
    return 1;
}
} // namespace

int main() {
    constexpr std::uint64_t code = 0x10000;
    constexpr std::uint64_t data = 0x20000;
    constexpr std::uint64_t gate = GuestMachine::import_begin;
    constexpr std::array<std::uint32_t, 6> instructions{
        0x1e270040, // fmov s0, w2
        0x1e270061, // fmov s1, w3
        0xd61f0080, // br x4 (keeps caller LR)
        0x9e670040, // fmov d0, x2
        0x9e670061, // fmov d1, x3
        0xd61f0080, // br x4
    };
    std::array<std::uint8_t, instructions.size() * 4> code_bytes{};
    for (std::size_t i = 0; i < instructions.size(); ++i)
        for (std::size_t j = 0; j < 4; ++j)
            code_bytes[i * 4 + j] = instructions[i] >> (j * 8);

    GuestMachine guest;
    if (!guest.map_region(code, code_bytes.size(), {true, false, true}, code_bytes.data(), code_bytes.size()) ||
        !guest.map_region(data, 4096, {true, true, false}) ||
        !guest.configure_thread(data + 4096) || has_guest_math_import("ceil") ||
        dispatch_guest_math("ceil", guest))
        return fail("initial setup or unknown-symbol rejection");

    constexpr TestCase samples[]{
        {"acosf", 1.0f, 0.0f, 0.0f}, {"asinf", -0.0f, 0.0f, -0.0f},
        {"atan2f", 1.0f, 0.0f, 1.57079632679f}, {"cosf", 0.0f, 0.0f, 1.0f},
        {"fmodf", -5.5f, 2.0f, -1.5f}, {"powf", 2.0f, 4.0f, 16.0f},
        {"sinf", -0.0f, 0.0f, -0.0f}, {"tanf", -0.0f, 0.0f, -0.0f},
    };
    for (std::size_t i = 0; i < std::size(samples); ++i) {
        const auto& s = samples[i];
        const auto address = gate + i * 4;
        if (!has_guest_math_import(s.name) || !guest.bind_import(address,
            [name = s.name](GuestMachine& current) { return dispatch_guest_math(name, current); }))
            return fail(s.name);
        const auto result = guest.call(code, {0, 0, bits<std::uint32_t>(s.x),
                                              bits<std::uint32_t>(s.y), address});
        if (result.status != CallStatus::returned || guest.read_float_bits(0) != bits<std::uint32_t>(s.expected))
            return fail(s.name);
    }

    const auto pow_gate = gate + 0x100;
    if (!has_guest_math_import("pow") || !guest.bind_import(pow_gate,
        [](GuestMachine& current) { return dispatch_guest_math("pow", current); }))
        return fail("pow gate");
    const auto result = guest.call(code + 12, {0, 0, bits<std::uint64_t>(2.0),
                                              bits<std::uint64_t>(8.0), pow_gate});
    if (result.status != CallStatus::returned || guest.read_double_bits(0) != bits<std::uint64_t>(256.0))
        return fail("pow binary64 register result");

    const auto sincos_gate = gate + 0x104;
    if (!has_guest_math_import("sincosf") || !guest.bind_import(sincos_gate,
        [](GuestMachine& current) { return dispatch_guest_math("sincosf", current); }))
        return fail("sincosf gate");
    const auto minus_zero = bits<std::uint32_t>(-0.0f);
    const auto trig = guest.call(code, {data, data + 4, minus_zero, 0, sincos_gate});
    if (trig.status != CallStatus::returned || read32(guest, data) != minus_zero ||
        read32(guest, data + 4) != bits<std::uint32_t>(1.0f))
        return fail("sincosf FP input and integer pointer arguments");
    for (auto bad : {std::uint64_t{0}, code, data + 4094}) {
        const auto rejected = guest.call(code, {data, bad, 0, 0, sincos_gate});
        if (rejected.status != CallStatus::import_failed || read32(guest, data) != minus_zero)
            return fail("sincosf invalid output preflight (no partial write)");
    }

    const auto domain = guest.call(code, {0, 0, bits<std::uint32_t>(2.0f), 0, gate});
    if (domain.status != CallStatus::returned ||
        !std::isnan(bits<float>(guest.read_float_bits(0))))
        return fail("acosf domain");
    std::puts("A64 guest math: all 10 imports, scalar ABI, signed zero, NaN, and checked sincosf writes passed");
}
