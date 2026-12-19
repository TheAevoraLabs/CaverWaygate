#include <dynarmic/interface/A64/a64.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <optional>

namespace {

using Dynarmic::A64::VAddr;
using Dynarmic::A64::Vector;
using Dynarmic::A64::Exception;
using Dynarmic::A64::Jit;

constexpr VAddr code = 0x1000;
constexpr VAddr data = 0x2000;
constexpr std::array<std::uint32_t, 5> program{
    0xf9400020, // ldr x0, [x1]
    0x91000800, // add x0, x0, #2
    0xf9000420, // str x0, [x1, #8]
    0xd40000e1, // svc #7 (test sentinel, not a system call)
    0x14000000, // b . (bounded if the sentinel fails to stop)
};

// Stock 1.4.13 AArch64 Vector2::Vector2(Vector3 const&), ELF VA 0x53988c.
constexpr std::array<std::uint8_t, 12> vector2_bytes{
    0x20, 0x00, 0x40, 0xfd, // ldr d0, [x1]
    0x00, 0x00, 0x00, 0xfd, // str d0, [x0]
    0xc0, 0x03, 0x5f, 0xd6, // ret
};
constexpr VAddr vector2_return = code + vector2_bytes.size();

struct Machine final : Dynarmic::A64::UserCallbacks {
    std::array<std::uint8_t, 32> memory{};
    std::array<std::uint32_t, 5> guest_code = program;
    Jit* jit{};
    std::uint64_t ticks = 32;
    bool done = false;
    bool fault = false;

    bool accessible(VAddr address, std::size_t size) const {
        return address >= data && address - data <= memory.size() - size;
    }

    void fail() {
        fault = true;
        if (jit) jit->HaltExecution();
    }

    template<class T> T read(VAddr address) {
        if (!accessible(address, sizeof(T))) { fail(); return {}; }
        T result{};
        for (std::size_t i = 0; i < sizeof(T); ++i)
            result |= static_cast<T>(memory[address - data + i]) << (8 * i);
        return result;
    }

    template<class T> void write(VAddr address, T value) {
        if (fault) return;
        if (!accessible(address, sizeof(T))) { fail(); return; }
        for (std::size_t i = 0; i < sizeof(T); ++i)
            memory[address - data + i] = static_cast<std::uint8_t>(value >> (8 * i));
    }

    std::optional<std::uint32_t> MemoryReadCode(VAddr address) override {
        if (address < code || (address - code) % 4 != 0 || (address - code) / 4 >= guest_code.size())
            return std::nullopt;
        return guest_code[(address - code) / 4];
    }

    std::uint8_t MemoryRead8(VAddr a) override { return read<std::uint8_t>(a); }
    std::uint16_t MemoryRead16(VAddr a) override { return read<std::uint16_t>(a); }
    std::uint32_t MemoryRead32(VAddr a) override { return read<std::uint32_t>(a); }
    std::uint64_t MemoryRead64(VAddr a) override { return read<std::uint64_t>(a); }
    Vector MemoryRead128(VAddr a) override {
        if (!accessible(a, 16)) { fail(); return {}; }
        return {MemoryRead64(a), MemoryRead64(a + 8)};
    }
    void MemoryWrite8(VAddr a, std::uint8_t v) override { write(a, v); }
    void MemoryWrite16(VAddr a, std::uint16_t v) override { write(a, v); }
    void MemoryWrite32(VAddr a, std::uint32_t v) override { write(a, v); }
    void MemoryWrite64(VAddr a, std::uint64_t v) override { write(a, v); }
    void MemoryWrite128(VAddr a, Vector v) override {
        if (!accessible(a, 16)) { fail(); return; }
        MemoryWrite64(a, v[0]); MemoryWrite64(a + 8, v[1]);
    }

    void InterpreterFallback(VAddr, std::size_t) override { fail(); }
    void CallSVC(std::uint32_t immediate) override {
        if (fault) return;
        if (immediate != 7) { fail(); return; }
        done = true;
        jit->HaltExecution();
    }
    void ExceptionRaised(VAddr, Exception) override { fail(); }
    void AddTicks(std::uint64_t used) override { ticks -= std::min(ticks, used); }
    std::uint64_t GetTicksRemaining() override { return ticks; }
    std::uint64_t GetCNTPCT() override { return 32 - ticks; }
};

bool run(VAddr pc, VAddr address, bool expect_fault) {
    Machine machine;
    Dynarmic::A64::UserConfig config{};
    config.callbacks = &machine;
    Jit jit(config);
    machine.jit = &jit;
    machine.MemoryWrite64(data, 40);
    jit.SetPC(pc);
    jit.SetRegister(1, address);
    jit.Run();
    if (expect_fault)
        return machine.fault && !machine.done && machine.MemoryRead64(data + 8) == 0;
    return !machine.fault && machine.done && jit.GetRegister(0) == 42 &&
           machine.MemoryRead64(data) == 40 && machine.MemoryRead64(data + 8) == 42;
}

bool run_vector2(const std::array<std::uint8_t, 12>& input) {
    Machine machine;
    for (std::size_t i = 0; i < input.size() / 4; ++i) {
        machine.guest_code[i] = 0;
        for (std::size_t j = 0; j < 4; ++j)
            machine.guest_code[i] |= std::uint32_t(input[i * 4 + j]) << (8 * j);
    }

    constexpr VAddr source = data;
    constexpr VAddr destination = data + 16;
    constexpr std::uint32_t x = 0x3fc00000; // 1.5f
    constexpr std::uint32_t y = 0xc0100000; // -2.25f
    constexpr std::uint32_t z = 0x40f00000; // 7.5f
    constexpr std::uint32_t guard = 0xdeadbeef;
    machine.MemoryWrite32(source, x);
    machine.MemoryWrite32(source + 4, y);
    machine.MemoryWrite32(source + 8, z);
    machine.MemoryWrite32(destination + 8, guard);
    machine.MemoryWrite32(destination + 12, guard);

    Dynarmic::A64::UserConfig config{};
    config.callbacks = &machine;
    Jit jit(config);
    machine.jit = &jit;
    jit.SetPC(code);
    jit.SetRegister(0, destination);
    jit.SetRegister(1, source);
    jit.SetRegister(30, vector2_return);
    jit.Run();
    return !machine.fault && machine.done &&
           machine.MemoryRead32(destination) == x &&
           machine.MemoryRead32(destination + 4) == y &&
           machine.MemoryRead32(destination + 8) == guard &&
           machine.MemoryRead32(destination + 12) == guard &&
           machine.MemoryRead32(source) == x &&
           machine.MemoryRead32(source + 4) == y &&
           machine.MemoryRead32(source + 8) == z;
}

int vector2_probe() {
    std::array<std::uint8_t, vector2_bytes.size()> input{};
    if (std::fread(input.data(), 1, input.size(), stdin) != input.size() ||
        std::getc(stdin) != EOF || std::ferror(stdin) || input != vector2_bytes) {
        std::fputs("Expected exactly the 12 stock Vector2 probe bytes on stdin\n", stderr);
        return 2;
    }
    if (!run_vector2(input)) {
        std::fputs("Stock Vector2: copy or LR return failed\n", stderr);
        return 1;
    }
    std::puts("Stock 1.4.13 A64 Vector2 constructor: x/y copied, guard and source unchanged, LR return passed");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--vector2-probe-bytes")
        return vector2_probe();
    if (argc != 1) {
        std::fputs("Usage: a64_smoke [--vector2-probe-bytes]\n", stderr);
        return 2;
    }
    if (!run(code, data, false)) { std::fputs("A64 arithmetic/load/store/sentinel failed\n", stderr); return 1; }
    if (!run(code, data + 32, true)) { std::fputs("A64 unmapped read failed\n", stderr); return 1; }
    if (!run(code + program.size() * 4, data, true)) { std::fputs("A64 unmapped fetch failed\n", stderr); return 1; }
    std::puts("A64 synthetic smoke: arithmetic, load/store, sentinel, bad data, bad code passed");
}
