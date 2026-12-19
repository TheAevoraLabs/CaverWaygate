// SPDX-License-Identifier: GPL-3.0-only
#include "gameplay_hooks.h"
#include <algorithm>
#include <cstdio>
#include <limits>
#include <string>

namespace swordfare::sre {
namespace {
using Word=cpu::GuestMachine::Address;
constexpr Word gate_base=cpu::GuestMachine::import_begin+0x6100;
constexpr Word guest_text=0x29a10000;
constexpr Word callback_page=guest_text+0x1000;
constexpr Word stock_handle=0x7ffffff10000;
constexpr Word handle_start=0x7ffffff20000;
constexpr char library_name[]="libswordigo.so";
constexpr char support_text[]="Swordfare ARM64 gameplay hooks (scoped compatibility)";
struct Symbol { std::string_view name; Word offset,size; };
// Swordigo 1.4.13 build 49, from its dynamic symbol table. The stock
// preflight verifies the complete input image before the runner maps it.
constexpr Symbol targets[]{
    {"_ZNK5Caver7Vector25AngleEv",0x539bb4,0x5c},
    {"_ZN5Caver19GameSceneController6UpdateEf",0x4265e8,0x7c4},
    {"_ZN5Caver19GameSceneController12UpdateTargetEv",0x426dac,0xb0},
    {"_ZN5Caver19GameSceneController12BeginCastingERKN5boost10shared_ptrINS_5SkillEEE",0x4281fc,0xc90},
    {"_ZN5Caver19GameSceneController12CanCastSkillERKN5boost10shared_ptrINS_5SkillEEE",0x429034,0x2c},
    {"_ZN5Caver10CaverShell10TouchBeganERKNS_7FWTouchE",0x323cb0,0xdc},
    {"_ZN5Caver10CaverShell10TouchMovedERKNS_7FWTouchE",0x323d8c,0xd8},
    {"_ZN5Caver10CaverShell10TouchEndedERKNS_7FWTouchE",0x323e64,0xd8},
    {"_ZN5Caver10CaverShell14TouchCancelledERKNS_7FWTouchE",0x323f3c,0xd8},
    {"_ZN5Caver13GameSceneView23InitWithSceneControllerERKN5boost10shared_ptrINS_19GameSceneControllerEEE",0x429b30,0x660},
    {"_ZN5Caver15GameOverlayView17InitWithGameStateERKN5boost10shared_ptrINS_9GameStateEEE",0x48a0c4,0x57c},
    {"_ZN5Caver15GameOverlayView17SetControlsHiddenEb",0x48b6f0,0x258},
    {"_ZN5Caver15GameOverlayView26SetControlButtonsInvisibleEb",0x48cf58,0x48},
    {"_ZN5Caver15GameOverlayViewD2Ev",0x48af44,0x730},
    {"_ZN5Caver19GameSceneController19GameControlButtonUpENS_17GameControlButtonE",0x428e8c,0x38},
    {"_ZN5Caver19GameSceneController21GameControlButtonDownENS_17GameControlButtonE",0x427d70,0x48c},
    {"_ZN5Caver19GameSceneControllerD2Ev",0x439888,0x22c},
};
bool word(cpu::GuestMachine& guest,Word pointer,Word value) {
    std::array<std::uint8_t,8> data{};
    for (unsigned i=0;i<8;++i) data[i]=static_cast<std::uint8_t>(value>>(8*i));
    return guest.write(pointer,data.data(),data.size());
}
std::string string(cpu::GuestMachine& guest,Word pointer) {
    std::string out;
    if (!pointer || pointer>std::numeric_limits<Word>::max()-255) return out;
    for (unsigned i=0;i<256;++i) {
        char c;
        if (!guest.read(pointer+i,&c,1)) return {};
        if (!c) return out;
        out.push_back(c);
    }
    return {};
}
const Symbol* named(std::string_view name) {
    for (const auto& symbol:targets) if (symbol.name==name) return &symbol;
    return nullptr;
}
const Symbol* at(Word base,Word address,bool exact=false) {
    if (address<base) return nullptr;
    for (const auto& symbol:targets)
        if (address-base>=symbol.offset && address-base-symbol.offset<(exact?1:symbol.size)) return &symbol;
    return nullptr;
}
bool a64(Word mode) { return mode==0 || mode==3; }
}

enum class GameplayHooks::Op {
    init,enable_log,info,open,close,bias,handle_bias,path,path_at,mapping,
    symbol,symbol_at,address,hook,hook_addr,hook_named,hook_offset,enable,disable,remove,
    original,pristine,last,total,ordinal,previous,next
};

const GameplayHooks::Entry GameplayHooks::entries_[]{
    {"GlossInit",Op::init},{"ProHookInit",Op::init},
    {"GlossEnableLog",Op::enable_log},{"ProHookEnableLog",Op::enable_log},
    {"ProHookGetInfo",Op::info},{"GlossOpen",Op::open},{"ProHookOpen",Op::open},
    {"GlossClose",Op::close},{"ProHookClose",Op::close},
    {"GlossGetLibBias",Op::bias},{"ProHookGetLibBias",Op::bias},
    {"GlossGetLibBiasEx",Op::handle_bias},{"GlossGetLibPath",Op::path},
    {"GlossGetLibPathEx",Op::path_at},{"GlossFindLibMapping",Op::mapping},
    {"GlossSymbol",Op::symbol},{"ProHookSymbol",Op::symbol},
    {"GlossSymbolEx",Op::symbol_at},{"GlossAddr",Op::address},
    {"GlossHook",Op::hook},{"ProHook",Op::hook},
    {"GlossHookAddr",Op::hook_addr},{"ProHookAddr",Op::hook_addr},
    {"GlossHookByName",Op::hook_named},{"ProHookByName",Op::hook_named},
    {"GlossHookAddrByName",Op::hook_offset},{"ProHookAddrByName",Op::hook_offset},
    {"GlossHookEnable",Op::enable},{"ProHookEnable",Op::enable},
    {"GlossHookDisable",Op::disable},{"ProHookDisable",Op::disable},
    {"GlossHookDelete",Op::remove},{"ProHookDelete",Op::remove},
    {"GlossHookGetOldFunc",Op::original},{"GlossHookGetOriglFunc",Op::pristine},
    {"GlossHookGetLastHook",Op::last},{"GlossHookGetTotalCount",Op::total},
    {"GlossHookGetCount",Op::ordinal},{"GlossHookGetPrevHook",Op::previous},{"GlossHookGetNextHook",Op::next},
};
bool GameplayHooks::runtime_library(std::string_view name) {
    return name=="libGlossHook.so" || name=="libProHook.so";
}
std::optional<GameplayHooks::Word> GameplayHooks::resolve(std::string_view name) const {
    for (std::size_t i=0;i<std::size(entries_);++i)
        if (entries_[i].name==name) return gate_base+4*i;
    return {};
}
std::optional<GameplayHooks::Word> GameplayHooks::stock_symbol(std::string_view name) const {
    const auto value=named(name);
    if (!base_ || !value) return {};
    return base_+value->offset;
}
bool GameplayHooks::configure(const loader::Plan& stock,const std::vector<loader::Plan>& modules) {
    if (base_ || stock.base!=0x01000000 || modules.empty()) return false;
    base_=stock.base;
    for (const auto& region:stock.regions) {
        if (region.address<base_ || region.bytes.size()>UINT64_MAX-region.address) return false;
        image_size_=std::max(image_size_,region.address-base_+region.bytes.size());
    }
    for (const auto& symbol:targets) {
        if (!std::any_of(stock.regions.begin(),stock.regions.end(),[&](const auto& region) {
            const auto address=base_+symbol.offset;
            return (region.flags&1) && address>=region.address && region.bytes.size()>=symbol.size &&
                   address-region.address<=region.bytes.size()-symbol.size;
        })) return false;
    }
    for (const auto& module:modules) {
        auto& owner=owners_.emplace_back();
        for (const auto& region:module.regions)
            if (region.flags&1) owner.push_back({region.address,region.address+region.bytes.size()});
    }
    std::array<std::uint8_t,128> data{};
    std::copy_n(library_name,sizeof library_name,data.begin());
    std::copy_n(support_text,sizeof support_text,data.begin()+32);
    if (!guest_.map_region(guest_text,0x1000,{true,false,false},data.data(),data.size()) ||
        !guest_.map_region(callback_page,0x1000,{true,true,false})) return false;
    for (std::size_t i=0;i<std::size(entries_);++i) {
        const auto op=entries_[i].op;
        if (!guest_.bind_import(gate_base+4*i,[this,op](auto& guest) {return dispatch(op,guest);})) return false;
    }
    return true;
}

std::optional<std::size_t> GameplayHooks::owner(Word pc) const {
    for (std::size_t i=0;i<owners_.size();++i)
        for (const auto& span:owners_[i])
            if (pc>=span.start && pc<span.end) return i;
    return {};
}
std::size_t GameplayHooks::installed() const {
    return std::count_if(records_.begin(),records_.end(),[](const auto& record){return record.live;});
}

std::optional<Word> GameplayHooks::install(Word target,Word replacement,Word old,Word callback) {
    const auto caller=owner(guest_.read_register(30));
    const auto module=caller?caller:active_;
    const auto symbol=at(base_,target,true);
    if (!module || owner(replacement)!=module || (callback && owner(callback)!=module) ||
        !symbol || used_==records_.size() || (old && !guest_.can_write(old,8))) return {};
    const auto original=guest_.install_guest_detour(target,replacement);
    if (!original) return {};
    const Word handle=handle_start+used_*16, buffer=callback_page+used_*32;
    if (old && !word(guest_,old,*original)) {
        guest_.remove_guest_detour(*original);
        return {};
    }
    if (callback &&
        (!word(guest_,buffer,handle) || !word(guest_,buffer+8,guest_text) ||
         !word(guest_,buffer+16,target) || !word(guest_,buffer+24,symbol->size) ||
         !guest_.schedule_callback(callback,{buffer},[handle](auto& g){return g.write_register(0,handle);}))) {
        guest_.remove_guest_detour(*original);
        if (old) word(guest_,old,0);
        return {};
    }
    records_[used_++]={*original,target,*module,true,true};
    if (log_) std::fprintf(stderr,"Swordfare: gameplay hook installed for %s\n",symbol->name.data());
    return handle;
}

bool GameplayHooks::dispatch(Op op,cpu::GuestMachine& guest) {
    Args a{};
    for (std::size_t i=0;i<a.size();++i) a[i]=guest.read_register(i);
    const auto ret=[&](Word value){return guest.write_register(0,value);};
    const auto lib=[&](Word name){return string(guest,name)==library_name;};
    const auto inside=[&](Word address){return address>=base_ && address-base_<image_size_;};
    const auto live_handle=[&](Word handle){return handle==stock_handle && opens_;};
    const auto resolve_named=[&](Word name,Word size) {
        const auto sym=named(string(guest,name));
        return ret(sym && (!size || word(guest,size,sym->size)) ? base_+sym->offset : 0);
    };
    const auto record_for=[&](Word handle)->Record*{
        if (handle<handle_start || (handle-handle_start)%16) return nullptr;
        const auto idx=(handle-handle_start)/16;
        return idx<used_ && records_[idx].live ? &records_[idx] : nullptr;
    };
    switch (op) {
        case Op::init: return ret(0); // already initialized by the session; no Android linker registration
        case Op::enable_log: log_=a[0]!=0; return ret(0);
        case Op::info: return ret(guest_text+32);
        case Op::open: if (!lib(a[0]) || opens_==4096) return ret(0); ++opens_; return ret(stock_handle);
        case Op::close: if (!live_handle(a[0])) return ret(UINT64_MAX); --opens_; return ret(0);
        case Op::bias: return ret(lib(a[0]) ? base_ : 0);
        case Op::handle_bias: return ret(live_handle(a[0]) ? base_ : 0);
        case Op::path: return ret(live_handle(a[0]) ? guest_text : 0);
        case Op::path_at: return ret(inside(a[0]) && a[1] && guest.write(a[1],library_name,sizeof library_name));
        case Op::mapping:
            if (static_cast<std::uint32_t>(a[1])!=UINT32_MAX || !lib(a[0])) return ret(0);
            if ((a[2] && !guest.write(a[2],library_name,sizeof library_name)) ||
                (a[3] && !word(guest,a[3],image_size_))) return ret(0);
            return ret(base_);
        case Op::symbol: return live_handle(a[0]) ? resolve_named(a[1],a[2]) : ret(0);
        case Op::symbol_at: return inside(a[0]) ? resolve_named(a[1],a[2]) : ret(0);
        case Op::address: {
            const auto sym=at(base_,a[0]);
            return ret(sym && (!a[1] || word(guest,a[1],base_+sym->offset)) &&
                (!a[2] || word(guest,a[2],sym->size)) &&
                (!a[3] || guest.write(a[3],sym->name.data(),sym->name.size()+1)));
        }
        case Op::hook: return ret(install(a[0],a[1],a[2],0).value_or(0));
        case Op::hook_addr: return ret(a64(a[4]) ? install(a[0],a[1],a[2],0).value_or(0) : 0);
        case Op::hook_named: {
            const auto symbol=lib(a[0])?named(string(guest,a[1])):nullptr;
            return ret(symbol?install(base_+symbol->offset,a[2],a[3],a[4]).value_or(0):0);
        }
        case Op::hook_offset: return ret(lib(a[0]) && a64(a[5]) && a[1]<image_size_ ?
            install(base_+a[1],a[2],a[3],a[6]).value_or(0) : 0);
        case Op::enable: case Op::disable: case Op::remove: case Op::original: case Op::pristine: {
            auto record=record_for(a[0]);
            auto caller=owner(guest.read_register(30));
            if (!caller) caller=active_;
            if (!record || caller!=record->owner) return ret(0);
            if (op==Op::original) return ret(record->original);
            if (op==Op::pristine) return ret(guest.pristine_guest_entry(record->original).value_or(0));
            if (op==Op::remove) {
                if (guest.remove_guest_detour(record->original)) record->live=false;
            } else if (guest.set_guest_detour_enabled(record->original,op==Op::enable)) {
                record->enabled=op==Op::enable;
            }
            return ret(0);
        }
        case Op::last: case Op::total: {
            if (!a64(a[1])) return ret(0);
            Word latest=0,total=0;
            for (std::size_t i=0;i<used_;++i)
                if (records_[i].live && records_[i].target==a[0]) { latest=handle_start+16*i; ++total; }
            return ret(op==Op::last?latest:total);
        }
        case Op::ordinal: case Op::previous: case Op::next: {
            const auto record=record_for(a[0]);
            if (!record) return ret(0);
            Word ordinal=0,previous=0;
            bool found=false;
            for (std::size_t i=0;i<used_;++i) {
                if (!records_[i].live || records_[i].target!=record->target) continue;
                const auto handle=handle_start+16*i;
                if (handle==a[0]) {
                    if (op==Op::ordinal) return ret(ordinal+1);
                    if (op==Op::previous) return ret(previous);
                    found=true;
                } else if (found) return ret(handle);
                previous=handle; ++ordinal;
            }
            return ret(0);
        }
    }
    return false;
}
}
