#include "guest_locale.h"

#include "../cpu/guest_machine.h"

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <ctime>
#include <locale.h>
#include <map>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace swordfare::platform {
namespace {
using Word = std::uint64_t;
using Guest = cpu::GuestMachine;
constexpr std::size_t max_string = 64 * 1024;
constexpr Word logical_begin = 0x600000000000;
constexpr std::size_t max_handles = 4096;
constexpr std::uint32_t e_noent = 2, e_nomem = 12, e_inval = 22, e_range = 34;
constexpr std::size_t decimal_offset = 96, empty_offset = 98, c_offset = 99, utf8_offset = 101;

enum class Mode { c, utf8 };

std::optional<Mode> mode_for(std::string_view name) {
    if (name == "C" || name == "POSIX") return Mode::c;
    if (name.empty() || name == "C.UTF-8" || name == "en_US.UTF-8") return Mode::utf8;
    return std::nullopt;
}

struct RestoreErrno { int saved = errno; ~RestoreErrno() { errno = saved; } };

struct Locale {
    explicit Locale(locale_t value = nullptr) : value(value) {}
    ~Locale() { if (value) ::freelocale(value); }
    Locale(Locale&& from) noexcept : value(from.value) { from.value = nullptr; }
    Locale(const Locale&) = delete;
    locale_t value;
};

template<class T> void pack_le(std::uint8_t* dst, T value) {
    static_assert(std::is_unsigned_v<T>);
    for (std::size_t i = 0; i < sizeof(T); ++i) dst[i] = static_cast<std::uint8_t>(value >> (8 * i));
}
template<class T> bool write_le(Guest& guest, Word at, T value) {
    std::array<std::uint8_t, sizeof(T)> bytes{};
    pack_le(bytes.data(), value);
    return guest.write(at, bytes.data(), bytes.size());
}

template<class Char>
bool read_string(Guest& guest, Word address, std::basic_string<Char>& out, std::size_t limit = max_string) {
    if (!address || address > UINT64_MAX - limit * sizeof(Char)) return false;
    for (std::size_t i = 0; i < limit; ++i) {
        std::array<std::uint8_t, sizeof(Char)> bytes{};
        if (!guest.read(address + i * sizeof(Char), bytes.data(), bytes.size())) return false;
        std::uint32_t value{};
        for (std::size_t j = 0; j < bytes.size(); ++j) value |= std::uint32_t(bytes[j]) << (8 * j);
        if (!value) return true;
        if constexpr (sizeof(Char) == 4)
            if (value > 0x10ffff) return false;
        out.push_back(static_cast<Char>(value));
    }
    return false;
}

struct Classifier { std::string_view name; int (*fn)(wint_t, locale_t); };
constexpr Classifier classifiers[]{
    {"iswalnum_l", ::iswalnum_l}, {"iswalpha_l", ::iswalpha_l},
    {"iswblank_l", ::iswblank_l}, {"iswcntrl_l", ::iswcntrl_l},
    {"iswdigit_l", ::iswdigit_l}, {"iswgraph_l", ::iswgraph_l},
    {"iswlower_l", ::iswlower_l}, {"iswprint_l", ::iswprint_l},
    {"iswpunct_l", ::iswpunct_l}, {"iswspace_l", ::iswspace_l},
    {"iswupper_l", ::iswupper_l}, {"iswxdigit_l", ::iswxdigit_l},
};

constexpr std::array<std::string_view, 17> known{
    "newlocale", "freelocale", "duplocale", "uselocale", "setlocale", "localeconv",
    "strcoll", "strcoll_l", "strxfrm_l", "wcscoll_l", "wcsxfrm_l", "towlower_l",
    "towupper_l", "strtoll_l", "strtoull_l", "strftime_l", "__ctype_get_mb_cur_max"
};

std::uint32_t signed_word(int value) { return static_cast<std::uint32_t>(value); }
static_assert(sizeof(wchar_t) == 4 && sizeof(long long) == 8);

} // namespace

struct GuestLocale::State {
    Guest& guest;
    Word errno_cell;
    Word static_base;
    Locale c;
    Locale utf8;
    Mode default_mode = Mode::utf8;
    Word current = android_global_locale;
    Word next_handle = logical_begin;
    std::map<Word, Locale> handles;
    std::map<Word, Mode> modes;
    bool static_mapped = false;

    State(Guest& g, Word error, Word storage)
        : guest(g), errno_cell(error), static_base(storage),
          c(::newlocale(LC_ALL_MASK, "C", nullptr)),
          utf8(::newlocale(LC_ALL_MASK, "C.UTF-8", nullptr)) {
        if (!utf8.value) utf8.value = ::newlocale(LC_ALL_MASK, "C.utf8", nullptr);
        if (!storage || storage > UINT64_MAX - 128) return;
        std::array<std::uint8_t, 128> bytes{};
        pack_le(bytes.data(), storage + decimal_offset);
        for (std::size_t i = 1; i < 10; ++i) pack_le(bytes.data() + i * 8, storage + empty_offset);
        // AArch64 Android's plain char is unsigned. Bionic uses CHAR_MAX here.
        for (std::size_t i = 80; i < 94; ++i) bytes[i] = 255;
        bytes[decimal_offset] = '.';
        std::memcpy(bytes.data() + c_offset, "C", 2);
        std::memcpy(bytes.data() + utf8_offset, "C.UTF-8", 8);
        static_mapped = guest.map_region(storage, bytes.size(), {true, false, false},
                                         bytes.data(), bytes.size());
    }

    Word arg(std::size_t index) const { return guest.read_register(index); }
    bool result(Word value) { return guest.write_register(0, value); }
    bool error(std::uint32_t value) { return errno_cell && write_le(guest, guest.errno_address(errno_cell), value); }
    bool failure(std::uint32_t value) { return error(value) && result(0); }

    locale_t native(Mode mode) const { return mode == Mode::c ? c.value : utf8.value; }
    locale_t lookup(Word handle) const {
        const auto found = handles.find(handle);
        return found == handles.end() ? nullptr : found->second.value;
    }

    bool allocate_locale(Mode mode) {
        if (!native(mode)) return failure(e_noent);
        if (handles.size() >= max_handles) return failure(e_nomem);
        const auto handle = next_handle;
        auto copy = Locale(::duplocale(native(mode)));
        if (!copy.value) return failure(e_nomem);
        auto it = handles.emplace(handle, std::move(copy)).first;
        try { modes.emplace(handle, mode); }
        catch (...) { handles.erase(it); return failure(e_nomem); }
        next_handle += 8;
        return result(handle);
    }

    bool dispatch(std::string_view name) {
        if (name == "newlocale") {
            if ((static_cast<std::uint32_t>(arg(0)) & ~android_category_mask) || !arg(1))
                return failure(e_inval);
            std::string locale_name;
            if (!read_string(guest, arg(1), locale_name, 128)) return false;
            const auto mode = mode_for(locale_name);
            // Bionic deliberately ignores base: a fresh locale is returned.
            return mode ? allocate_locale(*mode) : failure(e_noent);
        }
        if (name == "freelocale") {
            if (!arg(0)) return true;
            if (!handles.erase(arg(0))) return false;
            modes.erase(arg(0));
            if (current == arg(0)) current = android_global_locale;
            return true;
        }
        if (name == "duplocale") {
            if (arg(0) == android_global_locale) return allocate_locale(default_mode);
            const auto found = modes.find(arg(0));
            return found == modes.end() ? failure(e_inval) : allocate_locale(found->second);
        }
        if (name == "uselocale") {
            if (arg(0) && arg(0) != android_global_locale && !lookup(arg(0))) return failure(e_inval);
            const auto previous = current;
            if (arg(0)) current = arg(0);
            return result(previous);
        }
        if (name == "setlocale") {
            if (static_cast<std::uint32_t>(arg(0)) > 12) return failure(e_inval);
            if (!static_mapped) return false;
            if (arg(1)) {
                std::string locale_name;
                if (!read_string(guest, arg(1), locale_name, 128)) return false;
                const auto mode = mode_for(locale_name);
                if (!mode) return failure(e_noent);
                default_mode = *mode;
            }
            return result(static_base + (default_mode == Mode::c ? c_offset : utf8_offset));
        }
        if (name == "localeconv") return static_mapped && result(static_base);
        if (name == "__ctype_get_mb_cur_max") {
            auto mode = default_mode;
            if (current != android_global_locale) mode = modes.at(current);
            return result(mode == Mode::c ? 1 : 4);
        }

        if (name == "towlower_l" || name == "towupper_l") {
            const auto loc = lookup(arg(1));
            if (!loc) return false;
            const auto ch = static_cast<wint_t>(arg(0));
            return result(name == "towlower_l" ? ::towlower_l(ch, loc) : ::towupper_l(ch, loc));
        }
        for (const auto& classifier : classifiers) {
            if (name == classifier.name) {
                const auto loc = lookup(arg(1));
                return loc && result(classifier.fn(static_cast<wint_t>(arg(0)), loc) != 0);
            }
        }

        if (name == "strcoll" || name == "strcoll_l") {
            const auto loc = name == "strcoll" ?
                (current == android_global_locale ? native(default_mode) : lookup(current)) :
                lookup(arg(2));
            std::string a, b;
            return loc && read_string(guest, arg(0), a) && read_string(guest, arg(1), b) &&
                   result(signed_word(::strcoll_l(a.c_str(), b.c_str(), loc)));
        }
        if (name == "wcscoll_l") {
            const auto loc = lookup(arg(2));
            std::wstring a, b;
            return loc && read_string(guest, arg(0), a) && read_string(guest, arg(1), b) &&
                   result(signed_word(::wcscoll_l(a.c_str(), b.c_str(), loc)));
        }
        if (name == "strftime_l") return format_time();
        if (name == "strxfrm_l") return transform<char>(::strxfrm_l);
        if (name == "wcsxfrm_l") return transform<wchar_t>(::wcsxfrm_l);
        if (name == "strtoll_l" || name == "strtoull_l")
            return convert_integer(name == "strtoll_l");
        return false;
    }

    template<class Char, class Fn> bool transform(Fn fn) {
        const auto loc = lookup(arg(3));
        const auto count = arg(2);
        std::basic_string<Char> input;
        if (!loc || count > max_string || !read_string(guest, arg(1), input) ||
            (count && (!arg(0) || !guest.can_write(arg(0), count * sizeof(Char)))))
            return false;
        const auto needed = fn(nullptr, input.c_str(), 0, loc);
        if (needed < count) {
            std::vector<Char> converted(needed + 1);
            if (fn(converted.data(), input.c_str(), converted.size(), loc) != needed) return false;
            std::vector<std::uint8_t> bytes(converted.size() * sizeof(Char));
            for (std::size_t i = 0; i < converted.size(); ++i) {
                using Unsigned = std::make_unsigned_t<Char>;
                pack_le(bytes.data() + i * sizeof(Char), static_cast<Unsigned>(converted[i]));
            }
            if (!guest.write(arg(0), bytes.data(), bytes.size())) return false;
        }
        // POSIX does not specify destination contents for count <= needed.
        return result(needed);
    }

    bool format_time() {
        const auto output = arg(0), size = arg(1);
        const auto loc = lookup(arg(4));
        std::string format, zone;
        std::array<std::uint8_t, 56> guest_tm{};
        if (!loc || size > max_string ||
            (size && (!output || !guest.can_write(output, size))) ||
            !read_string(guest, arg(2), format, 4096) ||
            !arg(3) || !guest.read(arg(3), guest_tm.data(), guest_tm.size()))
            return false;
        auto read_bits = [&](std::size_t offset, std::size_t length) {
            Word value = 0;
            for (std::size_t i = 0; i < length; ++i)
                value |= Word(guest_tm[offset + i]) << (8 * i);
            return value;
        };
        auto get_int = [&](unsigned slot) {
            const auto raw = static_cast<std::uint32_t>(read_bits(slot * 4, 4));
            std::int32_t value;
            std::memcpy(&value, &raw, sizeof(value));
            return value;
        };
        std::tm host_tm{};
        host_tm.tm_sec = get_int(0);
        host_tm.tm_min = get_int(1);
        host_tm.tm_hour = get_int(2);
        host_tm.tm_mday = get_int(3);
        host_tm.tm_mon = get_int(4);
        host_tm.tm_year = get_int(5);
        host_tm.tm_wday = get_int(6);
        host_tm.tm_yday = get_int(7);
        host_tm.tm_isdst = get_int(8);
        const auto raw_offset = read_bits(40, 8), zone_address = read_bits(48, 8);
        std::int64_t offset;
        std::memcpy(&offset, &raw_offset, sizeof(offset));
        host_tm.tm_gmtoff = offset;
        // Keep host libc out of undefined time-table indexing. Android's
        // ordinary ranges include second 60 for a leap second.
        if (host_tm.tm_sec < 0 || host_tm.tm_sec > 60 ||
            host_tm.tm_min < 0 || host_tm.tm_min > 59 ||
            host_tm.tm_hour < 0 || host_tm.tm_hour > 23 ||
            host_tm.tm_mday < 1 || host_tm.tm_mday > 31 ||
            host_tm.tm_mon < 0 || host_tm.tm_mon > 11 ||
            host_tm.tm_wday < 0 || host_tm.tm_wday > 6 ||
            host_tm.tm_yday < 0 || host_tm.tm_yday > 365)
            return false;
        if (zone_address && !read_string(guest, zone_address, zone, 128)) return false;
        // An empty explicit zone avoids looking at the host process's TZ.
        host_tm.tm_zone = zone.c_str();
        if (!size) return result(0);
        std::vector<char> converted(size);
        const auto length = ::strftime_l(converted.data(), converted.size(), format.c_str(), &host_tm, loc);
        if ((length || converted[0] == '\0') &&
            !guest.write(output, converted.data(), length + 1))
            return false;
        return result(length);
    }

    bool convert_integer(bool is_signed) {
        const auto loc = lookup(arg(3));
        const auto source = arg(0);
        const auto endptr = arg(1);
        std::string input;
        if (!loc || (endptr && !guest.can_write(endptr, sizeof(Word))) ||
            !read_string(guest, source, input)) return false;
        const auto raw = static_cast<std::uint32_t>(arg(2));
        if (raw != 0 && (raw < 2 || raw > 36))
            return (!endptr || write_le(guest, endptr, source)) && failure(e_inval);
        char* end = nullptr;
        errno = 0;
        const auto value = is_signed ? static_cast<Word>(::strtoll_l(input.c_str(), &end, raw, loc))
                                     : static_cast<Word>(::strtoull_l(input.c_str(), &end, raw, loc));
        const int host_error = errno;
        if (!end || (host_error && host_error != ERANGE && host_error != EINVAL)) return false;
        if (endptr && !write_le(guest, endptr, source + static_cast<Word>(end - input.c_str())))
            return false;
        if (host_error && !error(host_error == ERANGE ? e_range : e_inval)) return false;
        return result(value);
    }
};

GuestLocale::GuestLocale(Guest& g, Word error, Word storage) {
    const RestoreErrno guard;
    state_ = std::make_unique<State>(g, error, storage);
}
GuestLocale::~GuestLocale() = default;

bool GuestLocale::has_import(std::string_view name) {
    for (auto n : known) if (n == name) return true;
    for (const auto& item : classifiers) if (name == item.name) return true;
    return false;
}

bool GuestLocale::dispatch(std::string_view name) {
    const RestoreErrno guard;
    return state_->dispatch(name);
}

} // namespace swordfare::platform
