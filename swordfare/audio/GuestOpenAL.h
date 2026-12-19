#pragma once

#include "OpenALHost.h"

#include <cstdint>
#include <string_view>
#include <unordered_set>

namespace swordfare::cpu { class GuestMachine; }

namespace swordfare::audio {

// Per-runner, single owner thread. Guest-visible ALC handles are logical tokens;
// AL numeric names are scoped to this module's private context and tracked.
class GuestOpenAL {
public:
    static bool Supports(std::string_view name) noexcept;
    bool Dispatch(std::string_view name, cpu::GuestMachine &guest);

private:
    OpenALHost host_;
    std::uint64_t generation_ = 1;
    std::uint64_t device_ = 0;
    std::uint64_t context_ = 0;
    std::unordered_set<unsigned> buffers_;
    std::unordered_set<unsigned> sources_;
};
} // namespace swordfare::audio
