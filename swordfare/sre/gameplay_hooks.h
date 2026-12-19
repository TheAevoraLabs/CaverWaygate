// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../cpu/guest_machine.h"
#include "../loader/plan.h"
#include <array>
#include <optional>
#include <string_view>
#include <vector>

namespace swordfare::sre {

// Compatibility imports for the verified stock game, not a host patcher.
class GameplayHooks {
public:
    using Word=cpu::GuestMachine::Address;
    explicit GameplayHooks(cpu::GuestMachine& guest) : guest_(guest) {}
    bool configure(const loader::Plan& stock,const std::vector<loader::Plan>& modules);
    void begin_module(std::size_t id) { active_=id; }
    void end_module() { active_.reset(); }
    std::optional<Word> resolve(std::string_view name) const;
    std::optional<Word> stock_symbol(std::string_view name) const;
    static bool runtime_library(std::string_view);
    std::size_t installed() const;

private:
    struct Span { Word start,end; };
    struct Record { Word original=0,target=0; std::size_t owner=0; bool live=false,enabled=false; };
    using Args=std::array<Word,8>;
    enum class Op;
    struct Entry { std::string_view name; Op op; };
    static const Entry entries_[];
    bool dispatch(Op,cpu::GuestMachine&);
    std::optional<std::size_t> owner(Word return_pc) const;
    std::optional<Word> install(Word target,Word detour,Word old,Word callback);
    cpu::GuestMachine& guest_;
    Word base_=0, image_size_=0, opens_=0;
    bool log_=false;
    std::optional<std::size_t> active_;
    std::vector<std::vector<Span>> owners_;
    std::array<Record,64> records_{};
    std::size_t used_=0;
};
}
