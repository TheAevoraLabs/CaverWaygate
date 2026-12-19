#pragma once

#include "swordfare/cpu/guest_machine.h"
#include <functional>
#include <map>
#include <optional>
#include <string_view>

namespace swordfare::platform {
class GuestPthread {
public:
    using Machine = cpu::GuestMachine;
    using Word = Machine::Address;
    using Current = std::function<Word()>;
    // Schedule a cooperative retry of the same import, preserving registers.
    using Wait = std::function<bool()>;
    struct Attributes {
        Word stack_base = 0;
        Word stack_size = 1024 * 1024 - 16 * 1024;
        Word guard_size = 4096;
        bool detached = false;
    };
    GuestPthread(Machine&, Current, Wait);
    std::optional<Attributes> decode_attr(Word) const;
    std::optional<Machine::Import> dispatch(std::string_view);
private:
    struct Lock {
        Word writer = 0;
        std::map<Word, unsigned> readers;
    };
    Machine& guest_;
    Current current_;
    Wait wait_;
    std::map<Word, Lock> locks_;
    bool execute(std::string_view, Machine&);
};
}
