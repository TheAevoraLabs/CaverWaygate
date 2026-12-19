// SPDX-License-Identifier: GPL-3.0-only
#include "stock_controls.h"
#include <cmath>
#include <string_view>

namespace swordfare::desktop {
namespace {
using Word=StockControls::Word;
// One digested stock layout, not a second symbol address table. See
// DESKTOP-CONTROLS.md for the IDA methods proving each group of fields.
constexpr std::string_view stock_sha="c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d";
struct Layout {
    static constexpr Word window_root=272,window_modals=416,modal=48,nav_current=80;
    static constexpr Word game_controller=200,game_scene_view=216;
    static constexpr Word controller_scene=32,character=224,scene_pause_count=32;
    static constexpr Word view_interactive=245,view_cinematic=400;
    static constexpr Word nav_delegate=72,controller_nav_delegate=64;
    static constexpr Word death_ad_handled=80,death_profile=88,death_owned_view=104;
    static constexpr Word death_elapsed=120,death_continuing=124,death_view_delegate=256,death_delegate=72;
    static constexpr Word view_overlay=272,overlay_invisible=308,overlay_buttons=312;
    static constexpr Word overlay_delegate=256,game_control_delegate=80,button_invisible=284;
    static constexpr Word scene_components=392,collection_begin=0,collection_end=8;
    static constexpr Word component_object=40,portal_tap_to_enter=176,portal_prompt=184;
    static constexpr Word bubble_handles_touch=108,bubble_showing=109,bubble_view=112;
    static constexpr Word controller_view=24,picker_delegate=264,picker_slots=312,picker_count=304;
    static constexpr Word shared_ptr_stride=16,slot_skill=288,slot_unlocked=304;
};
constexpr unsigned button_for(Action a) {
    switch(a) {
    case Action::Left:return 1;case Action::Right:return 2;case Action::Jump:return 3;
    case Action::Attack:return 4;case Action::Interact:return 5;case Action::Magic:return 6;
    case Action::SkillPicker:return 7;case Action::Pause:return 8;case Action::Potion:return 9;
    }
    return 0;
}
constexpr bool continuous(unsigned button) {return button>=1 && button<=3;}
}
bool StockControls::configure(const loader::Plan& plan) {
    if (plan.stock_sha256!=stock_sha) return false;
    const auto get=[&](std::string_view name,unsigned type)->Word {
        const loader::PlanExport* result=nullptr;
        for (const auto& e:plan.exports) {
            if (e.name!=name) continue;
            if (e.type!=type || (result && result->address!=e.address)) return 0;
            result=&e;
        }
        if (!result || result->size<(type==1?24u:4u)) return 0;
        for (const auto& r:plan.regions) {
            if ((r.flags&(type==2?1:4)) && result->address>=r.address &&
                result->address-r.address<r.bytes.size() &&
                result->size<=r.bytes.size()-(result->address-r.address)) return result->address;
        }
        return 0;
    };
    back_=get("Java_com_touchfoo_swordigo_Native_handleBackButtonPress",2);
    down_=get("_ZN5Caver18GameViewController21GameControlButtonDownENS_17GameControlButtonE",2);
    up_=get("_ZN5Caver18GameViewController19GameControlButtonUpENS_17GameControlButtonE",2);
    collection_=get("_ZN5Caver16ComponentManager31ComponentCollectionForInterfaceEl",2);
    portal_=get("_ZN5Caver15PortalComponent9InterfaceEv",2);
    bubble_=get("_ZN5Caver19TextBubbleComponent9InterfaceEv",2);
    window_vt_=get("_ZTVN5Caver9GUIWindowE",1);
    nav_vt_=get("_ZTVN5Caver23GUINavigationControllerE",1);
    game_vt_=get("_ZTVN5Caver18GameViewControllerE",1);
    controller_vt_=get("_ZTVN5Caver19GameSceneControllerE",1);
    scene_view_vt_=get("_ZTVN5Caver13GameSceneViewE",1);
    death_vt_=get("_ZTVN5Caver22GameOverViewControllerE",1);
    death_view_vt_=get("_ZTVN5Caver12GameOverViewE",1);
    death_continue_=get("_ZN5Caver22GameOverViewController23GameOverViewDidContinueEPNS_12GameOverViewE",2);
    overlay_vt_=get("_ZTVN5Caver15GameOverlayViewE",1);
    button_vt_=get("_ZTVN5Caver9GUIButtonE",1);
    set_buttons_invisible_=get("_ZN5Caver15GameOverlayView26SetControlButtonsInvisibleEb",2);
    portal_vt_=get("_ZTVN5Caver15PortalComponentE",1);
    bubble_vt_=get("_ZTVN5Caver19TextBubbleComponentE",1);
    picker_controller_vt_=get("_ZTVN5Caver25SkillPickerViewControllerE",1);
    picker_view_vt_=get("_ZTVN5Caver15SkillPickerViewE",1);
    picker_slot_vt_=get("_ZTVN5Caver12MenuItemSlotE",1);
    picker_select_=get("_ZN5Caver15SkillPickerView20MenuItemSlotSelectedEPNS_12MenuItemSlotE",2);
    picker_dismiss_=get("_ZN5Caver15SkillPickerView7DismissEv",2);
    if (!down_ || !up_ || !window_vt_ || !nav_vt_ || !game_vt_ || !controller_vt_ ||
        !scene_view_vt_ || !collection_ || !portal_ || !bubble_ || !portal_vt_ || !bubble_vt_) return false;
    main_window_=get("_ZN5Caver9GUIWindow10mainWindowEv",2);
    return main_window_!=0;
}
bool StockControls::is_type(Word object,Word table) const {
    return table && read<Word>(object,0).value_or(0)==table+16;
}
std::optional<StockControls::Current> StockControls::read_current(const Invoke& invoke) {
    Current result;
    if (!main_window_) return result;
    if (!invoke("desktop main window",main_window_,{})) return {};
    const Word window=guest_.read_register(0);
    if (!is_type(window,window_vt_)) return result;
    const auto modals=read<Word>(window,Layout::window_modals);
    const auto root=read<Word>(window,Layout::window_root);
    if (!modals || !root || !*root) return result;
    result.modal=*modals!=0;
    Word game=*root;
    if (is_type(game,nav_vt_)) {
        const auto covered=read<Word>(game,Layout::modal);
        if (!covered) return result;
        result.nav=game;
        result.modal|=*covered!=0;
        game=read<Word>(game,Layout::nav_current).value_or(0);
    }
    result.foreground=game;
    if (!is_type(game,game_vt_)) return result;
    const auto game_modal=read<Word>(game,Layout::modal);
    if (!game_modal) return result;
    result.game_modal=*game_modal;
    result.modal|=*game_modal!=0;
    result.game=game;
    const Word controller=read<Word>(game,Layout::game_controller).value_or(0);
    const Word view=read<Word>(game,Layout::game_scene_view).value_or(0);
    if (!is_type(controller,controller_vt_) || !is_type(view,scene_view_vt_)) return result;
    result.controller=controller;result.view=view;
    result.scene=read<Word>(controller,Layout::controller_scene).value_or(0);
    const auto paused=read<std::int32_t>(result.scene,Layout::scene_pause_count);
    const auto cinematic=read<std::uint8_t>(view,Layout::view_cinematic);
    const auto interactive=read<std::uint8_t>(view,Layout::view_interactive);
    if (!paused || !cinematic || !interactive || !read<Word>(controller,Layout::character).value_or(0))
        return result;
    result.cinematic=*cinematic!=0 || *paused>0;
    result.playable=!result.modal && !result.cinematic && *interactive==1 && *paused==0;
    return result;
}
std::optional<StockControls::TouchHud> StockControls::read_touch_hud(const Current& cur) const {
    const auto overlay=read<Word>(cur.view,Layout::view_overlay).value_or(0);
    if (!is_type(overlay,overlay_vt_) ||
        read<Word>(overlay,Layout::overlay_delegate).value_or(0)!=cur.game+Layout::game_control_delegate) return {};
    const auto invisible=read<std::uint8_t>(overlay,Layout::overlay_invisible);
    if (!invisible || *invisible>1) return {};
    TouchHud hud{overlay,{},*invisible!=0};
    for (std::size_t i=0;i<hud.buttons.size();++i) {
        const Word button=read<Word>(overlay,Layout::overlay_buttons+i*Layout::shared_ptr_stride).value_or(0);
        // The stock setter dereferences all six without checks. Never overwrite
        // a nonuniform state set by another client; it cannot be restored via this setter.
        if (!is_type(button,button_vt_) ||
            read<std::uint8_t>(button,Layout::button_invisible)!=invisible) return {};
        hud.buttons[i]=button;
    }
    return hud;
}

bool StockControls::pointer(Word phase,Word id,const Invoke& invoke) {
    if (!desktop_hud_ || !id || id>64) return true;
    const auto bit=std::uint64_t{1}<<(id-1);
    if (phase==2 || phase==3) active_pointers_&=~bit;
    if (phase!=1) return true;
    active_pointers_|=bit;
    if (!*desktop_hud_ || !set_buttons_invisible_) return true;
    const auto cur=read_current(invoke);
    if (!cur) return false;
    if (cur->playable) *desktop_hud_=false;
    return true;
}

bool StockControls::draw_with_touch_hud(const Invoke& invoke,const std::function<bool()>& draw) {
    if (!desktop_hud_.value_or(false) || active_pointers_ || !set_buttons_invisible_) return draw();
    const auto cur=read_current(invoke);
    if (!cur) return false;
    if (!cur->playable) return draw();
    const auto hud=read_touch_hud(*cur);
    if (!hud || hud->invisible) return draw();
    // Gesty uses the same narrow setter. Swordfare only borrows it during
    // drawing, after game/mod updates, so neither touch dispatch nor native
    // lifecycle callbacks see a host-imposed visibility state.
    if (!invoke("desktop hide touch buttons",set_buttons_invisible_,{hud->overlay,1})) return false;
    if (!draw()) return false; // the runner is already terminating
    ++hud_hidden_frames_;
    const auto after=read_current(invoke);
    if (!after) return false;
    if (after->game!=cur->game || after->view!=cur->view || after->controller!=cur->controller) return true;
    const auto live=read_touch_hud(*after);
    return !live || live->overlay!=hud->overlay || live->buttons!=hud->buttons || !live->invisible ||
        invoke("desktop restore touch buttons",set_buttons_invisible_,{hud->overlay,0});
}

std::optional<bool> StockControls::prompt(Word scene,Word interface,
                                          const std::function<bool(Word)>& active,const Invoke& invoke) {
    if (!scene || scene>UINT64_MAX-Layout::scene_components) return false;
    // The verified stock implementation keys its managed collection by the
    // address of the component's Interface function (not its return value).
    if (!invoke("desktop context collection",collection_,{scene+Layout::scene_components,interface}))
        return {};
    const Word coll=guest_.read_register(0);
    const auto lo=read<Word>(coll,Layout::collection_begin);
    const auto hi=read<Word>(coll,Layout::collection_end);
    if (!lo || !hi || !*lo || *hi<*lo || (*hi-*lo)%8 || (*hi-*lo)/8>4096) return false;
    for (Word it=*lo;it<*hi;it+=8) {
        const Word component=read<Word>(it,0).value_or(0);
        if (component && active(component)) return true;
    }
    return false;
}
std::optional<unsigned> StockControls::interact(const Current& cur,const Invoke& invoke) {
    const auto ready=prompt(cur.scene,portal_,[&](Word p) {
        return is_type(p,portal_vt_) && read<Word>(p,Layout::component_object).value_or(0) &&
            read<std::uint8_t>(p,Layout::portal_tap_to_enter).value_or(0)==1 &&
            read<Word>(p,Layout::portal_prompt).value_or(0);
    },invoke);
    if (!ready) return {};
    if (*ready) return 10;
    const auto talking=prompt(cur.scene,bubble_,[&](Word p) {
        return is_type(p,bubble_vt_) && read<Word>(p,Layout::component_object).value_or(0) &&
            read<std::uint8_t>(p,Layout::bubble_handles_touch).value_or(0)==1 &&
            read<std::uint8_t>(p,Layout::bubble_showing).value_or(0)==1 &&
            read<Word>(p,Layout::bubble_view).value_or(0);
    },invoke);
    if (!talking) return {};
    return *talking?11:5;
}
bool StockControls::send(Word game,unsigned button,bool down,const Invoke& invoke) {
    if (!invoke(down?"desktop stock button down":"desktop stock button up",
                down?down_:up_,{game,button})) return false;
    if (down) {++presses_;++button_presses_.at(button);} else ++releases_;
    return true;
}
bool StockControls::back(const Invoke& invoke) {
    return !back_ || !env_ || !klass_ || invoke("desktop stock back",back_,{env_,klass_});
}
bool StockControls::event(Action a,bool down,const Invoke& invoke) {
    const auto index=static_cast<unsigned>(a);
    auto& held=held_.at(index);
    if (!down && !held.game) return true;
    const auto current=read_current(invoke);
    if (!current) return false;
    const auto cur=*current;
    if (!down) {
        const auto old=held;held={};
        if (old.game!=cur.game || old.controller!=cur.controller ||
            (!continuous(old.button) && !cur.playable)) return true;
        return send(old.game,old.button,false,invoke);
    }
    if (a==Action::Pause && !cur.playable) {
        if (cur.cinematic && !cur.modal && cur.controller)
            return send(cur.game,13,true,invoke) && send(cur.game,13,false,invoke);
        return back(invoke);
    }
    if (!cur.playable) {
        // Only an active stock talk prompt is reachable while Lua pauses a
        // scene; arbitrary gameplay keys must not advance the cutscene.
        if (a!=Action::Interact || !cur.cinematic || cur.modal || !cur.controller) return true;
        const auto context=interact(cur,invoke);
        if (!context) return false;
        return *context!=11 || (send(cur.game,11,true,invoke) && send(cur.game,11,false,invoke));
    }
    const auto button=a==Action::Interact ? interact(cur,invoke):std::optional<unsigned>{button_for(a)};
    if (!button) return false;
    use_desktop_hud();
    if (!send(cur.game,*button,true,invoke)) return false;
    held={cur.game,cur.controller,*button};
    return true;
}
bool StockControls::cancel(const Invoke& invoke) {
    pending_skill_.reset();
    bool need=false;
    for (const auto& item:held_) need|=item.game&&continuous(item.button);
    if (!need) {held_={};return true;}
    const auto cur=read_current(invoke);
    if (!cur) return false;
    for (auto& item:held_) {
        const auto old=item;item={};
        if (old.game && continuous(old.button) && old.game==cur->game &&
            old.controller==cur->controller && !send(old.game,old.button,false,invoke)) return false;
    }
    return true;
}
bool StockControls::service_game_over(const Current& cur,const Invoke& invoke) {
    const Word controller=cur.foreground;
    if (cur.modal || !cur.nav || !is_type(controller,death_vt_) ||
        read<Word>(controller,Layout::controller_nav_delegate).value_or(0)!=cur.nav+Layout::nav_delegate) return true;
    const Word view=read<Word>(controller,Layout::death_owned_view).value_or(0);
    if (!is_type(view,death_view_vt_) ||
        read<Word>(controller,Layout::controller_view).value_or(0)!=view ||
        read<Word>(view,Layout::death_view_delegate).value_or(0)!=controller+Layout::death_delegate ||
        !read<Word>(controller,Layout::death_profile).value_or(0)) return true;
    const auto ad=read<std::uint8_t>(controller,Layout::death_ad_handled);
    const auto elapsed=read<float>(controller,Layout::death_elapsed);
    if (!ad || *ad>1 || !elapsed || !std::isfinite(*elapsed) || *elapsed<0 ||
        read<std::uint8_t>(controller,Layout::death_continuing).value_or(1)) return true;
    // Both Update and manual Continue inline the ad branch on build 49.
    // Latch only this live controller's one-shot bit, not the guest code.
    if (!*ad) {
        const std::uint8_t handled=1;
        if (!guest_.write(controller+Layout::death_ad_handled,&handled,sizeof handled)) return true;
        ++death_skipped_ads_;
    }
    if (*elapsed<=4.5f) return true;
    // The native method owns the save/profile and navigation handoff, and
    // latches its own continuation guard. Never retain pointers across frames.
    if (!invoke("offline stock death continuation",death_continue_,{controller,view})) return false;
    ++death_auto_continues_;
    return true;
}

bool StockControls::update(const Invoke& invoke) {
    bool need=pending_skill_.has_value();
    for (const auto& item:held_) need|=item.game!=0;
    const bool offline_death=death_continue_ && death_vt_ && death_view_vt_;
    if (!need && !offline_death) return true;
    const auto cur=read_current(invoke);
    if (!cur) return false;
    if (offline_death && !service_game_over(*cur,invoke)) return false;
    for (auto& item:held_) {
        if (!item.game) continue;
        if (item.game!=cur->game || item.controller!=cur->controller) item={};
        else if (!cur->playable) {
            const auto old=item;item={};
            if (continuous(old.button) && !send(old.game,old.button,false,invoke)) return false;
        }
    }
    return finish_skill(*cur,invoke);
}
bool StockControls::cancel_action(Action a,const Invoke& invoke) {
    auto& item=held_.at(static_cast<unsigned>(a));
    const auto old=item;item={};
    if (!old.game || !continuous(old.button)) return true;
    const auto cur=read_current(invoke);
    return cur && (old.game!=cur->game || old.controller!=cur->controller ||
                   send(old.game,old.button,false,invoke));
}
bool StockControls::select_skill(unsigned slot,const Invoke& invoke) {
    if (slot>=4 || !picker_select_ || !picker_dismiss_ ||
        !picker_controller_vt_ || !picker_view_vt_ || !picker_slot_vt_) return true;
    const auto cur=read_current(invoke);
    if (!cur) return false;
    if (!cur->game || !cur->controller) return true;
    const bool already_open=is_type(cur->game_modal,picker_controller_vt_);
    if (!already_open && !cur->playable) return true;
    if (!already_open) use_desktop_hud();
    if (!already_open && !send(cur->game,7,true,invoke)) return false;
    const auto next=read_current(invoke);
    if (!next) return false;
    if (next->game!=cur->game || next->controller!=cur->controller ||
        (next->game_modal && !is_type(next->game_modal,picker_controller_vt_))) return true;
    const bool opened=!already_open || (pending_skill_ && pending_skill_->opened &&
        pending_skill_->game==cur->game && pending_skill_->picker==next->game_modal);
    pending_skill_=SkillRequest{cur->game,cur->controller,next->game_modal,slot,30,opened};
    return finish_skill(*next,invoke);
}
bool StockControls::finish_skill(const Current& cur,const Invoke& invoke) {
    if (!pending_skill_) return true;
    auto& request=*pending_skill_;
    if (request.game!=cur.game || request.scene_controller!=cur.controller ||
        (request.picker && request.picker!=cur.game_modal) || !request.frames--) {
        pending_skill_.reset();return true;
    }
    if (!cur.game_modal) return true; // A stock modal may load on the next update.
    if (!is_type(cur.game_modal,picker_controller_vt_)) {
        pending_skill_.reset();return true;
    }
    request.picker=cur.game_modal;
    const Word view=read<Word>(request.picker,Layout::controller_view).value_or(0);
    if (!is_type(view,picker_view_vt_) ||
        read<std::uint8_t>(view,Layout::view_interactive).value_or(0)!=1 ||
        !read<Word>(view,Layout::picker_delegate).value_or(0) ||
        read<std::int32_t>(view,Layout::picker_count).value_or(0)!=4) return true;
    const Word slots=read<Word>(view,Layout::picker_slots).value_or(0);
    const Word slot=read<Word>(slots,request.slot*Layout::shared_ptr_stride).value_or(0);
    if (!is_type(slot,picker_slot_vt_)) return true;
    const bool unlocked=read<std::uint8_t>(slot,Layout::slot_unlocked).value_or(0)==1 &&
                        read<Word>(slot,Layout::slot_skill).value_or(0)!=0;
    const bool opened=request.opened;
    pending_skill_.reset();
    if (!unlocked) {
        ++skill_locked_;
        return !opened || invoke("desktop dismiss locked stock skill",picker_dismiss_,{view});
    }
    if (!invoke("desktop select stock skill",picker_select_,{view,slot})) return false;
    ++skill_selected_;
    return true;
}
bool StockControls::skip(const Invoke& invoke) {
    const auto cur=read_current(invoke);
    if (!cur) return false;
    return !cur->cinematic || cur->modal || !cur->controller ||
           (send(cur->game,13,true,invoke) && send(cur->game,13,false,invoke));
}
bool StockControls::backspace(const Invoke& invoke) {
    const auto cur=read_current(invoke);
    return cur && (!cur->modal || back(invoke));
}
}
