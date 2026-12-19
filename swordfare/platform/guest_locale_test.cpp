#include "guest_locale.h"
#include "../cpu/guest_machine.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <locale.h>
#include <string_view>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;
using swordfare::platform::GuestLocale;

namespace {
using Word = std::uint64_t;
constexpr Word code = 0x10000, data = 0x20000, storage = 0x30000;
constexpr Word error = data + 128, end = data + 136, out = data + 160;
constexpr Word mask = GuestLocale::android_category_mask;
constexpr Word global = GuestLocale::android_global_locale;
constexpr auto gate = GuestMachine::import_begin;

int failure(const char* label) {
    std::fprintf(stderr, "Guest locale failed: %s\n", label);
    return 1;
}
template<std::size_t N> Word get(GuestMachine& guest, Word addr) {
    std::array<std::uint8_t, N> bytes{};
    if (!guest.read(addr, bytes.data(), bytes.size())) return UINT64_MAX;
    Word value{};
    for (std::size_t i = 0; i < bytes.size(); ++i) value |= Word(bytes[i]) << (8 * i);
    return value;
}
bool set(GuestMachine& guest, Word at, const char* text) {
    return guest.write(at, text, std::strlen(text) + 1);
}
} // namespace

int main() {
    GuestMachine guest;
    GuestLocale locales(guest, error, storage);
    constexpr std::array<std::string_view, 17> imports{
        "newlocale", "freelocale", "uselocale", "duplocale", "setlocale", "localeconv",
        "__ctype_get_mb_cur_max", "strcoll_l", "strxfrm_l", "towlower_l", "iswupper_l",
        "strtoull_l", "strtoll_l", "wcscoll_l", "wcsxfrm_l", "strftime_l", "iswalpha_l"
    };
    constexpr std::array<std::uint8_t, 4> instruction{0xa0, 0x00, 0x1f, 0xd6}; // br x5
    if (!guest.map_region(code, instruction.size(), {true, false, true}, instruction.data(), instruction.size()) ||
        !guest.map_region(data, 0x1000, {true, true, false}) || !guest.configure_thread(data + 0x1000) ||
        !set(guest, data, "C") || !set(guest, data + 32, "en_US.UTF-8") || !set(guest, data + 64, "C.BAD"))
        return failure("setup");
    for (std::size_t i = 0; i < imports.size(); ++i)
        if (!GuestLocale::has_import(imports[i]) || !guest.bind_import(gate + i * 4,
            [name = imports[i], &locales](GuestMachine&) { return locales.dispatch(name); }))
            return failure("bind");
    auto call = [&](unsigned i, Word a=0, Word b=0, Word c=0, Word d=0, Word e=0) {
        return guest.call(code, {a,b,c,d,e,gate + 4*i});
    };

    const auto before = ::uselocale(nullptr);
    const auto c = call(0, mask, data).value;
    const auto utf8 = call(0, mask, data + 32, c).value;
    const auto copy = call(3, c).value;
    if (!c || !utf8 || !copy || c == utf8 || c == copy ||
        call(0, mask | 64, data).value || get<4>(guest, error) != 22 ||
        call(0, mask, data + 64).value || get<4>(guest, error) != 2 ||
        call(0, mask, code + 4).status != CallStatus::import_failed)
        return failure("Android newlocale masks, names, independent handles and pointer check");
    if (call(2).value != global || call(2, c).value != global || call(6).value != 1 ||
        call(2, utf8).value != c || call(6).value != 4 || call(2, global).value != utf8)
        return failure("guest uselocale round trip");
    if (call(4, 6, data).value != storage + 99 || call(4, 6).value != storage + 99 ||
        call(6).value != 1 || call(5).value != storage || get<8>(guest, storage) != storage + 96 ||
        get<1>(guest, storage + 96) != '.' || get<1>(guest, storage + 80) != 255 ||
        ::uselocale(nullptr) != before)
        return failure("guest-only setlocale / LP64 lconv / host locality");
    if (!set(guest, data + 64, "abc") || !set(guest, data + 96, "z") ||
        static_cast<std::uint32_t>(call(7, data + 64, data + 96, copy).value) < 0x80000000u ||
        call(8, out, data + 64, 8, copy).value != 3 || get<4>(guest, out) != 0x00636261 ||
        call(8, 0, data + 64, 0, copy).value != 3 ||
        call(9, 'A', c).value != 'a' || !call(10, 'A', c).value ||
        call(16, 0xe9, c).value || !call(16, 0xe9, utf8).value)
        return failure("collation, transform and C/UTF8 classification");
    if (!set(guest, data + 64, "4294967296!") || call(11, data + 64, end, 10, utf8).value != 4294967296ull ||
        get<8>(guest, end) != data + 74 || !set(guest, data + 64, "-0x20?") ||
        call(12, data + 64, end, 0, c).value != static_cast<Word>(-32) || get<8>(guest, end) != data + 69)
        return failure("LP64 signed and unsigned locale parsing");

    const std::array<std::uint8_t, 8> wa{'A', 0, 0, 0, 0, 0, 0, 0}, wb{'B', 0, 0, 0, 0, 0, 0, 0};
    if (!guest.write(data + 64, wa.data(), wa.size()) || !guest.write(data + 96, wb.data(), wb.size()) ||
        static_cast<std::uint32_t>(call(13, data + 64, data + 96, c).value) < 0x80000000u ||
        call(14, out, data + 64, 8, c).value != 1 || get<8>(guest, out) != 'A')
        return failure("wide guest collation and transform");

    // Fri Dec 19, 2026 03:02:01, explicit C locale (values are LE ARM64 tm).
    std::array<std::uint8_t, 56> tm{};
    constexpr std::array<unsigned,9> fields{1,2,3,19,11,126,6,352,0};
    for (std::size_t i=0;i<fields.size();++i) {
        tm[4*i] = fields[i] & 255;
        tm[4*i+1] = fields[i] >> 8;
    }
    if (!guest.write(data + 320, tm.data(), tm.size()) || !set(guest, data + 64, "%Y-%m-%d %H:%M:%S") ||
        call(15, out, 48, data + 64, data + 320, c).value != 19)
        return failure("format guest time");
    char datetime[20]{};
    if (!guest.read(out, datetime, sizeof(datetime)) || std::string_view(datetime) != "2026-12-19 03:02:01" ||
        call(15, out, 2, data + 64, data + 320, c).value != 0 ||
        call(1, copy).status != CallStatus::returned ||
        call(9, 'A', copy).status != CallStatus::import_failed ||
        call(9, 'A', c).value != 'a' || ::uselocale(nullptr) != before)
        return failure("time, size limit, handle revocation and no host uselocale change");

    std::puts("A64 guest locale: handles, Android masks/names, guest-only state, LP64/UTF8, collation and time passed");
}
