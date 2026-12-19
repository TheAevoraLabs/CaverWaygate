// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "desktop_bindings.h"
#include "../cpu/guest_machine.h"
#include "../loader/plan.h"
#include <array>
#include <functional>
#include <optional>

namespace swordfare::desktop {

// Host-side input adapter for the audited stock Android ARM64 build. Never
// retain/reroute a pointer by guessing which HUD pixel a control occupies.
class StockControls {
public:
    using Word=cpu::GuestMachine::Address;
    using Invoke=std::function<bool(const char*,Word,std::array<Word,8>)>;
    explicit StockControls(cpu::GuestMachine& guest): guest_(guest) {}
    bool configure(const loader::Plan&);
    bool identified() const {return main_window_!=0;}
    bool event(Action, bool down, const Invoke&);
    bool cancel(const Invoke&);
    bool cancel_action(Action,const Invoke&);
    void set_jni(Word env,Word klass) {env_=env;klass_=klass;}
    bool update(const Invoke&);
    bool skip(const Invoke&);
    bool select_skill(unsigned slot,const Invoke&);
    bool backspace(const Invoke&);
    std::size_t presses() const {return presses_;}
    std::size_t releases() const {return releases_;}
    const std::array<unsigned,14>& button_presses() const {return button_presses_;}
    std::size_t skill_selected() const {return skill_selected_;}
    std::size_t skill_locked() const {return skill_locked_;}
private:
    struct Current {
        Word game=0,controller=0,view=0,scene=0,game_modal=0;
        bool modal=false,cinematic=false,playable=false;
    };
    struct Held {Word game=0,controller=0;unsigned button=0;};
    static constexpr std::size_t actions=static_cast<unsigned>(Action::Pause)+1;
    std::optional<Current> read_current(const Invoke&);
    std::optional<unsigned> interact(const Current&,const Invoke&);
    std::optional<bool> prompt(Word scene,Word interface,
                               const std::function<bool(Word)>&,const Invoke&);
    bool send(Word game,unsigned button,bool down,const Invoke&);
    bool back(const Invoke&);
    bool finish_skill(const Current&,const Invoke&);
    bool is_type(Word object,Word vtable) const;
    template<class T> std::optional<T> read(Word base,Word offset) const {
        T value{};
        if (!base || base>UINT64_MAX-offset || !guest_.read(base+offset,&value,sizeof value)) return {};
        return value;
    }
    cpu::GuestMachine& guest_;
    Word env_=0,klass_=0;
    Word main_window_=0,back_=0,down_=0,up_=0,collection_=0,portal_=0,bubble_=0;
    Word nav_vt_=0,window_vt_=0,game_vt_=0,controller_vt_=0,scene_view_vt_=0;
    Word portal_vt_=0,bubble_vt_=0;
    Word picker_controller_vt_=0,picker_view_vt_=0,picker_slot_vt_=0,picker_select_=0,picker_dismiss_=0;
    struct SkillRequest {Word game,scene_controller,picker;unsigned slot,frames;bool opened;};
    std::optional<SkillRequest> pending_skill_;
    std::size_t skill_selected_=0,skill_locked_=0;
    std::array<Held,actions> held_{};
    std::size_t presses_=0,releases_=0;
    std::array<unsigned,14> button_presses_{};
};
}
