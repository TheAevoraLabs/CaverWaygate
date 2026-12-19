#include "guest_math.h"

#include "../cpu/guest_machine.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace swordfare::platform {
namespace {

struct Unary { std::string_view name; float (*fn)(float); };
struct Binary { std::string_view name; float (*fn)(float, float); };

constexpr Unary unary[] = {
    {"acosf", std::acos}, {"asinf", std::asin}, {"cosf", std::cos},
    {"sinf", std::sin}, {"tanf", std::tan},
};
constexpr Binary binary[] = {
    {"atan2f", std::atan2}, {"fmodf", std::fmod}, {"powf", std::pow}, {"hypotf", std::hypot},
};

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

template<class To, class From>
To bits(From from) {
    static_assert(sizeof(To) == sizeof(From));
    To result;
    std::memcpy(&result, &from, sizeof(result));
    return result;
}

std::array<std::uint8_t, 4> float_le(float value) {
    const auto raw = bits<std::uint32_t>(value);
    return {static_cast<std::uint8_t>(raw), static_cast<std::uint8_t>(raw >> 8),
            static_cast<std::uint8_t>(raw >> 16), static_cast<std::uint8_t>(raw >> 24)};
}

} // namespace

bool has_guest_math_import(std::string_view name) {
    if (name == "pow" || name == "sincosf" || name=="ldexp") return true;
    for (const auto& import : unary) if (import.name == name) return true;
    for (const auto& import : binary) if (import.name == name) return true;
    return false;
}

bool dispatch_guest_math(std::string_view name, cpu::GuestMachine& guest) {
    if (name=="ldexp") {
        const auto x=bits<double>(guest.read_double_bits(0));
        const auto exp=static_cast<std::int32_t>(guest.read_register(0));
        return guest.write_double_bits(0,bits<std::uint64_t>(std::ldexp(x,exp)));
    }
    if (name == "pow") {
        const auto x = bits<double>(guest.read_double_bits(0));
        const auto y = bits<double>(guest.read_double_bits(1));
        return guest.write_double_bits(0, bits<std::uint64_t>(std::pow(x, y)));
    }

    const auto x = bits<float>(guest.read_float_bits(0));
    if (name == "sincosf") {
        // Floating point and integer arguments use independently numbered
        // register banks: angle is s0, sine is x0, cosine is x1.
        const auto sine = guest.read_register(0);
        const auto cosine = guest.read_register(1);
        if (!sine || !cosine || !guest.can_write(sine, 4) || !guest.can_write(cosine, 4))
            return false;
        const auto s = float_le(std::sin(x));
        const auto c = float_le(std::cos(x));
        return guest.write(sine, s.data(), s.size()) && guest.write(cosine, c.data(), c.size());
    }
    for (const auto& import : unary) {
        if (import.name == name)
            return guest.write_float_bits(0, bits<std::uint32_t>(import.fn(x)));
    }
    for (const auto& import : binary) {
        if (import.name == name) {
            const auto y = bits<float>(guest.read_float_bits(1));
            return guest.write_float_bits(0, bits<std::uint32_t>(import.fn(x, y)));
        }
    }
    return false;
}

} // namespace swordfare::platform
