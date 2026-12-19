#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

namespace swordfare::cpu { class GuestMachine; }

namespace swordfare::platform {

class GuestLocale {
public:
    static constexpr std::uint32_t android_category_mask = 0x1fbf;
    static constexpr std::uint64_t android_global_locale = UINT64_MAX;

    GuestLocale(cpu::GuestMachine&, std::uint64_t guest_errno_address,
                std::uint64_t guest_static_address = 0x29002000);
    ~GuestLocale();
    GuestLocale(const GuestLocale&) = delete;
    GuestLocale& operator=(const GuestLocale&) = delete;

    static bool has_import(std::string_view name);
    bool dispatch(std::string_view name);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace swordfare::platform
