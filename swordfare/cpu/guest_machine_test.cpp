#include "guest_machine.h"

#include <array>
#include <cstdint>
#include <cstdio>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;

namespace {
constexpr std::uint64_t code = 0x10000;
constexpr std::uint64_t stack = 0x20000;
constexpr std::uint64_t tls = 0x21000;
constexpr std::uint64_t atomic_data = tls + 0x20;
constexpr auto import = GuestMachine::import_begin;

bool check(bool pass, const char* label) {
    if (!pass) std::fprintf(stderr, "GuestMachine failed: %s\n", label);
    return pass;
}
}

int main() {
    GuestMachine guest;
    const std::array<std::uint32_t, 31> words{
        0xaa1e03f3, // mov x19, x30
        0xd63f0020, // blr x1
        0xaa1303fe, // mov x30, x19
        0xd65f03c0, // ret
        0xd53bd040, // mrs x0, tpidr_el0
        0xd65f03c0, // ret
        0x14000000, // b .
        0xf9400000, // ldr x0, [x0]
        0xd65f03c0, // ret
        0x885f7c01, // ldxr w1, [x0]
        0x11000421, // add w1, w1, #1
        0x88027c01, // stxr w2, w1, [x0]
        0x2a0203e0, // mov w0, w2
        0xd65f03c0, // ret
        0xd65f03c0, // ret (separately addressable executable entry)
        0xaa1e03f3, // mov x19, x30
        0xaa0203f4, // mov x20, x2
        0xaa0103f5, // mov x21, x1
        0xd63f02a0, // loop: blr x21
        0x910012b5, // add x21, x21, #4
        0xd1000694, // sub x20, x20, #1
        0xb5ffffb4, // cbnz x20, loop
        0xaa1303fe, // mov x30, x19
        0xd65f03c0, // ret
        0xd503201f, // nop
        0xf9000001, // str x1, [x0]
        0xd65f03c0, // ret
        0x9e660000, // fmov x0,d0
        0xd65f03c0, // ret
        0x91000800, // add x0,x0,#2 (callback)
        0xd65f03c0, // ret to callback continuation gate
    };
    std::array<std::uint8_t, words.size() * 4> bytes{};
    for (std::size_t i = 0; i < words.size(); ++i)
        for (std::size_t j = 0; j < 4; ++j) bytes[i * 4 + j] = words[i] >> (j * 8);

    if (!check(guest.map_region(code, bytes.size(), {true, false, true}, bytes.data(), bytes.size()) &&
               guest.map_region(stack, 0x1000, {true, true, false}) &&
               guest.map_region(tls, 0x1000, {true, true, false}) &&
               guest.configure_thread(stack + 0x1000, tls), "initial mappings/SP/TLS")) return 1;
    if (!check(!guest.map_region(code + 4, 16, {true, false, true}) &&
               !guest.map_region(stack - 0x1000, 4096, {true, true, true}) &&
               !guest.map_region(import, 4, {true, false, true}) &&
               !guest.write(code, bytes.data(), 4), "overlap/W+X/gate rejection")) return 1;

    if (!check(guest.bind_import(import, [](GuestMachine& current) {
            return current.stack_pointer() == stack + 0x1000 &&
                   current.call(code).status == CallStatus::busy &&
                   current.write_float_bits(0, 0x3fc00000) &&
                   current.read_float_bits(0) == 0x3fc00000 &&
                   current.write_double_bits(1, 0x4008000000000000ull) &&
                   current.read_double_bits(1) == 0x4008000000000000ull &&
                   current.write_register(0, current.read_register(0) + 2);
        }), "bind host import")) return 1;

    const auto result = guest.call(code, {40, import});
    if (result.status != CallStatus::returned)
        std::fprintf(stderr, "import/return diagnostic: status=%d pc=%#llx fault=%#llx\n",
                     static_cast<int>(result.status), static_cast<unsigned long long>(result.pc),
                     static_cast<unsigned long long>(result.fault_address));
    if (!check(result.status == CallStatus::returned && result.value == 42 &&
               result.pc == GuestMachine::return_address, "import/resume/LR return")) return 1;
    const auto first_trace = guest.recent_imports();
    if (!check(first_trace.size() == 1 && first_trace[0].gate == import &&
               first_trace[0].caller_lr == code + 8, "import transition guest VAs")) return 1;
    const auto tls_result = guest.call(code + 16);
    if (!check(tls_result.status == CallStatus::returned && tls_result.value == tls, "guest TLS read")) return 1;
    if (!check(guest.recent_imports().empty(), "trace reset on next call")) return 1;
    if (!check(guest.call(code + 24, {}, 16).status == CallStatus::tick_limit, "endless branch budget")) return 1;
    const auto fault = guest.call(code + 28, {0xffff});
    if (!check(fault.status == CallStatus::memory_fault && fault.fault_address == 0xffff && fault.pc == code + 28,
               "unmapped guest data fault")) return 1;
    const auto gate_fault = guest.call(code, {40, import + 4});
    if (!check(gate_fault.status == CallStatus::memory_fault && gate_fault.fault_address == import + 4 && gate_fault.pc == import + 4,
               "unbound gate fetch fault")) return 1;
    if (!check(guest.call(stack).status == CallStatus::invalid_entry, "non-executable entry")) return 1;
    if (!check(guest.call(code, {8, import}).value == 10, "reuse after faults")) return 1;
    const auto atomic = guest.call(code + 36, {atomic_data});
    std::array<std::uint8_t, 4> value{};
    if (!check(atomic.status == CallStatus::returned && atomic.value == 0 &&
               guest.read(atomic_data, value.data(), value.size()) &&
               value == std::array<std::uint8_t, 4>{1, 0, 0, 0}, "guest load/store exclusive")) return 1;
    const auto write_fault = guest.call(code + 96, {code, 0});
    if (!check(write_fault.status == CallStatus::memory_fault && write_fault.fault_address == code &&
               write_fault.pc == code + 100, "exact store fault PC after preceding instruction")) return 1;
    constexpr std::uint64_t arg_bits = 0x4008000000000000ull;
    const auto mixed = guest.call(code+108, {}, 32, {arg_bits});
    if (!check(mixed.status == CallStatus::returned && mixed.value == arg_bits,
               "mixed JNI call seeds AAPCS64 scalar argument lanes")) return 1;
    constexpr auto callback_gate = import + 0x300;
    if (!check(guest.bind_import(callback_gate, [](GuestMachine& m) {
        return m.schedule_callback(code+116, {40}, [](GuestMachine& done) {
            return done.write_register(0,done.read_register(0)+1);
        });
    }), "bind callback continuation import")) return 1;
    const auto callback = guest.call(code,{0,callback_gate});
    if (!check(callback.status == CallStatus::returned && callback.value == 43,
               "guest callback return resumes original caller")) return 1;
    constexpr auto trace_start = import + 0x400;
    for (unsigned i = 0; i < 28; ++i) {
        if (!check(guest.bind_import(trace_start + 4 * i, [i](GuestMachine&) { return i < 27; }),
                   "bind all rolling trace entries")) return 1;
    }
    const auto trace_fault = guest.call(code + 60, {0, trace_start, 28});
    const auto trace = guest.recent_imports();
    if (!check(trace_fault.status == CallStatus::import_failed && trace.size() == 24,
               "trace capacity and final failed import")) return 1;
    for (std::size_t i = 0; i < trace.size(); ++i) {
        if (!check(trace[i].gate == trace_start + 4 * (i + 4) && trace[i].caller_lr == code + 76,
                   "rolling trace dispatch order")) return 1;
    }
    // Warm both cache lanes and cross immediately adjacent regions. Failed
    // transactions must not modify either host output or the guest prefix.
    constexpr auto adjacent = 0x30000;
    const std::array<std::uint8_t, 8> chunk{1, 2, 3, 4, 5, 6, 7, 8};
    const std::array<std::uint8_t, 8> guard{255, 255, 255, 255, 255, 255, 255, 255};
    std::array<std::uint8_t, 8> cross{};
    if (!check(guest.map_region(adjacent, 4, {true, true, false}) &&
               guest.map_region(adjacent + 4, 4, {true, true, false}) &&
               guest.map_region(adjacent + 8, 4, {true, false, false}) &&
               guest.map_region(adjacent + 12, 4, {false, false, true}) &&
               guest.write(adjacent, chunk.data(), chunk.size()) &&
               guest.read(adjacent, cross.data(), cross.size()) && cross == chunk &&
               guest.can_write(adjacent, chunk.size()) &&
               !guest.can_write(adjacent + 4, chunk.size()) &&
               !guest.write(adjacent + 4, guard.data(), guard.size()) &&
               guest.read(adjacent, cross.data(), cross.size()) && cross == chunk,
               "cross-region read/write and readonly-prefix atomicity")) return 1;
    cross = guard;
    if (!check(!guest.read(adjacent + 8, cross.data(), cross.size()) && cross == guard &&
               !guest.read(UINT64_MAX - 3, cross.data(), cross.size()) && cross == guard,
               "cross-region read rejection preserves result; no unsigned overflow")) return 1;
    std::puts("A64 guest machine: mappings, host import/return, TLS, FP registers, budget, exclusives, fault PCs, and bounded import trace passed");
}
