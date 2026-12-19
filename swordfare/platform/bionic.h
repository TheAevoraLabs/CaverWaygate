#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace swordfare::cpu { class GuestMachine; }

namespace swordfare::platform {

// Guest-only Bionic leaf services. The caller owns one mapped, writable
// arena per guest machine/thread context; it must remain mapped as long as
// imports are bound. The first 16 bytes are reserved for the errno cell.
class Bionic {
public:
    explicit Bionic(cpu::GuestMachine& guest, std::uint64_t base, std::size_t length);
    std::uint64_t allocate(std::size_t bytes);
    bool bind(std::string_view name, std::uint64_t import_address);
    static const std::vector<std::string_view>& supported_imports();

private:
    struct State;
    std::shared_ptr<State> state_;
    cpu::GuestMachine& guest_;
};

} // namespace swordfare::platform
