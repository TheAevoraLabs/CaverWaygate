#include "guest_machine.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;

int main(int argc, char** argv) {
    bool accelerated = false, readonly_source = false;
    for (int i = 1; i < argc; ++i) {
        const auto arg = std::string_view(argv[i]);
        if (arg == "--rw-page-table") accelerated = true;
        else if (arg == "--readonly-source") readonly_source = true;
        else return 2;
    }
    using Clock = std::chrono::steady_clock;
    constexpr std::uint64_t code = 0x10000, stack = 0x20000;
    constexpr std::uint64_t src = 0x100000, dst = 0x1000000;
    constexpr std::size_t length = 4 * 1024 * 1024;
    constexpr unsigned repeats = 64;
    constexpr std::array<std::uint32_t, 5> ins{
        0xf8408403, // ldr x3, [x0], #8
        0xf8008423, // str x3, [x1], #8
        0xf1000442, // subs x2, x2, #1
        0x54ffffa1, // b.ne loop
        0xd65f03c0, // ret
    };
    std::array<std::uint8_t, ins.size() * 4> code_bytes{};
    for (std::size_t i = 0; i < ins.size(); ++i)
        for (std::size_t j = 0; j < 4; ++j)
            code_bytes[4 * i + j] = static_cast<std::uint8_t>(ins[i] >> (j * 8));

    std::vector<std::uint8_t> input(length), result(length);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<std::uint8_t>((i * 137) ^ (i >> 9));
    GuestMachine guest(accelerated);
    if (!guest.map_region(code, code_bytes.size(), {true, false, true},
                          code_bytes.data(), code_bytes.size()) ||
        !guest.map_region(stack, 4096, {true, true, false}) ||
        !guest.map_region(src, length, {true, !readonly_source, false}, input.data(), input.size()) ||
        !guest.map_region(dst, length, {true, true, false}) ||
        !guest.configure_thread(stack + 4096))
        return 1;
    const auto copy = [&] {
        return guest.call(code, {src, dst, length / 8}, 4 * (length / 8) + 64).status == CallStatus::returned;
    };
    if (!copy()) return 1; // JIT warm-up, excluded from timing.
    const auto start = Clock::now();
    for (unsigned i = 0; i < repeats; ++i)
        if (!copy()) return 1;
    const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    if (!guest.read(dst, result.data(), result.size()) || result != input) return 1;
    const auto mib = static_cast<double>(length * repeats) / (1024 * 1024);
    std::printf("%s / %s: %.3f s, %.1f MiB/s (%u x %zu MiB; copied bytes verified)\n",
                accelerated ? "RW pages on" : "RW pages off", readonly_source ? "RO source" : "RW source",
                elapsed, mib / elapsed, repeats, length / (1024 * 1024));
}
