#pragma once

#include "swordfare/cpu/guest_machine.h"
#include <functional>
#include <optional>
#include <string_view>

namespace swordfare::platform {
// A bounded Android ARM64 printf subset. Output receives the opaque guest FILE
// cookie (0 for printf) and a counted string; no guest pointer reaches host stdio.
class GuestFormat {
public:
    using Word = cpu::GuestMachine::Address;
    using Output = std::function<bool(Word, std::string_view)>;

    using TaggedLog = std::function<bool(bool android, unsigned priority, std::string_view tag, std::string_view message)>;
    using Allocate = std::function<Word(std::size_t)>;

    GuestFormat(cpu::GuestMachine&, Word errno_cell, Output = {}, Allocate = {}, TaggedLog = {});
    std::optional<cpu::GuestMachine::Import> dispatch(std::string_view) const;

private:
    cpu::GuestMachine* guest_;
    Word errno_cell_;
    Output output_;
    Allocate allocate_;
    TaggedLog tagged_log_;
    struct LogState;
    std::shared_ptr<LogState> log_;
};
} // namespace swordfare::platform
