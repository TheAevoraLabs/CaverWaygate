#include "guest_numeric.h"

#include "../cpu/guest_machine.h"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <locale.h>
#include <optional>
#include <string>

namespace swordfare::platform {
namespace {

using Word = std::uint64_t;
using Guest = cpu::GuestMachine;

enum class Conversion { binary64, binary32, signed64, unsigned64 };

std::optional<Conversion> conversion_for(std::string_view name) {
    if (name == "strtod" || name == "atof") return Conversion::binary64;
    if (name == "strtof") return Conversion::binary32;
    if (name == "strtol" || name == "strtoll" || name == "atoi") return Conversion::signed64;
    if (name == "strtoul" || name == "strtoull") return Conversion::unsigned64;
    return std::nullopt;
}

class NumericLocale {
public:
    NumericLocale() : locale_(::newlocale(LC_ALL_MASK, "C", nullptr)) {}
    ~NumericLocale() { if (locale_) ::freelocale(locale_); }
    NumericLocale(const NumericLocale&) = delete;
    NumericLocale& operator=(const NumericLocale&) = delete;
    locale_t get() const { return locale_; }
private:
    locale_t locale_;
};

struct RestoreErrno {
    int saved = errno;
    ~RestoreErrno() { errno = saved; }
};

constexpr std::size_t max_string = 64 * 1024;

bool read_string(Guest& guest, Word start, std::string& result) {
    if (!start || start > std::numeric_limits<Word>::max() - max_string) return false;
    result.reserve(64);
    for (std::size_t i = 0; i < max_string; ++i) {
        char c{};
        if (!guest.read(start + i, &c, 1)) return false;
        if (!c) return true;
        result.push_back(c);
    }
    return false;
}

template<class T>
bool write_unsigned_le(Guest& guest, Word address, T value) {
    std::array<std::uint8_t, sizeof(T)> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<std::uint8_t>(value >> (8 * i));
    return guest.write(address, bytes.data(), bytes.size());
}

template<class To, class From>
To bits(From from) {
    static_assert(sizeof(To) == sizeof(From));
    To result;
    std::memcpy(&result, &from, sizeof(result));
    return result;
}

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
static_assert(sizeof(long long) == 8);
constexpr std::uint32_t android_einval = 22;
constexpr std::uint32_t android_erange = 34;

} // namespace

bool has_guest_numeric_import(std::string_view name) {
    return conversion_for(name).has_value();
}

bool dispatch_guest_numeric(std::string_view name, Guest& guest, Word guest_errno_address) {
    const RestoreErrno host_errno;
    const auto conversion = conversion_for(name);
    if (!conversion) return false;

    const auto source = guest.read_register(0);
    const bool convenience=name=="atof" || name=="atoi";
    const auto endptr = convenience ? 0 : guest.read_register(1);
    if ((endptr && !guest.can_write(endptr, sizeof(Word))) ||
        !guest_errno_address || !guest.can_write(guest_errno_address, sizeof(std::uint32_t)))
        return false;

    std::string input;
    if (!read_string(guest, source, input)) return false;

    const auto base = name=="atoi" ? 10 : bits<std::int32_t>(static_cast<std::uint32_t>(guest.read_register(2)));
    if ((*conversion == Conversion::signed64 || *conversion == Conversion::unsigned64) &&
        base != 0 && (base < 2 || base > 36)) {
        // Invalid-base conversion must not consume any of the input.
        return (!endptr || write_unsigned_le(guest, endptr, source)) &&
               write_unsigned_le(guest, guest_errno_address, android_einval) &&
               guest.write_register(0, 0);
    }

    static const NumericLocale locale;
    if (!locale.get()) return false;
    char* parsed_end = nullptr;
    Word result{};
    errno = 0;
    switch (*conversion) {
    case Conversion::binary64:
        result = bits<Word>(::strtod_l(input.c_str(), &parsed_end, locale.get()));
        break;
    case Conversion::binary32:
        result = bits<std::uint32_t>(::strtof_l(input.c_str(), &parsed_end, locale.get()));
        break;
    case Conversion::signed64:
        result = static_cast<Word>(::strtoll_l(input.c_str(), &parsed_end, base, locale.get()));
        break;
    case Conversion::unsigned64:
        result = static_cast<Word>(::strtoull_l(input.c_str(), &parsed_end, base, locale.get()));
        break;
    }
    const int conversion_errno = errno;
    if (!parsed_end || (conversion_errno && conversion_errno != ERANGE && conversion_errno != EINVAL))
        return false;
    if (endptr && !write_unsigned_le(guest, endptr, source + static_cast<Word>(parsed_end - input.c_str())))
        return false;
    if (conversion_errno && !write_unsigned_le(guest, guest_errno_address,
            conversion_errno == ERANGE ? android_erange : android_einval))
        return false;
    if (*conversion == Conversion::binary64) return guest.write_double_bits(0, result);
    if (*conversion == Conversion::binary32)
        return guest.write_float_bits(0, static_cast<std::uint32_t>(result));
    return guest.write_register(0,name=="atoi" ? static_cast<std::uint32_t>(result) : result);
}

} // namespace swordfare::platform
