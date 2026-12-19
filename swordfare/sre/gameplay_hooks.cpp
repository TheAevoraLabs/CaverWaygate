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
constexpr std::size_t callback_stride=4*sizeof(Word);
constexpr std::size_t callback_bytes=callback_stride*cpu::GuestMachine::max_guest_detours;
constexpr Word handle_stride=16;
static_assert(handle_start+handle_stride*cpu::GuestMachine::max_guest_detours<=0x7ffffff30000);
static_assert(callback_page+callback_bytes<=0x29b00000);

bool verified_function(const loader::PlanExport& symbol,const loader::Plan& image) {
    if (symbol.type!=2 || symbol.size<4 || symbol.address%4) return false;
    for (const auto& region:image.regions) {
        if ((region.flags&1) && symbol.address>=region.address &&
            symbol.address-region.address<region.bytes.size() &&
            symbol.size<=region.bytes.size()-(symbol.address-region.address)) return true;
    }
    return false;
}
bool word(cpu::GuestMachine& guest,Word pointer,Word value) {
    std::array<std::uint8_t,8> data{};
    for (unsigned i=0;i<8;++i) data[i]=static_cast<std::uint8_t>(value>>(8*i));
    return guest.write(pointer,data.data(),data.size());
}
std::string string(cpu::GuestMachine& guest,Word pointer) {
    std::string out;
    if (!pointer || pointer>std::numeric_limits<Word>::max()-1023) return out;
    for (unsigned i=0;i<1024;++i) {
        char c;
        if (!guest.read(pointer+i,&c,1)) return {};
        if (!c) return out;
        out.push_back(c);
    }
    return {};
}
bool a64(Word mode) { return mode==0 || mode==3; }
}

enum class GameplayHooks::Op {
    init,enable_log,info,open,close,bias,handle_bias,path,path_at,mapping,file_size,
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
    {"GlossGetLibFileSize",Op::file_size},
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
const loader::PlanExport* GameplayHooks::named(std::string_view name) const {
    const auto it=names_.find(name);
    return it==names_.end()?nullptr:it->second;
}
const loader::PlanExport* GameplayHooks::at(Word address,bool exact) const {
    if (exact) {
        const auto it=hook_entries_.find(address);
        return it==hook_entries_.end()?nullptr:it->second;
    }
    auto it=addresses_.upper_bound(address);
    while (it!=addresses_.begin()) {
        --it;
        if (address-it->first<std::max<Word>(1,it->second->size)) return it->second;
    }
    return nullptr;
}
std::optional<GameplayHooks::Word> GameplayHooks::stock_symbol(std::string_view name,unsigned type) const {
    const auto value=named(name);
    if (!value || (type && value->type!=type)) return {};
    return value->address;
}
bool GameplayHooks::configure(const loader::Plan& stock,const std::vector<loader::Plan>& modules) {
    if (base_ || stock.base!=0x01000000 || modules.empty() || stock.stock_sha256.empty()) {
        std::fprintf(stderr,"Swordfare stock symbol index missing; use the matching preflight build\n");
        return false;
    }
    base_=stock.base;file_size_=stock.stock_file_size;
    for (const auto& region:stock.regions) {
        if (region.address<base_ || region.bytes.size()>UINT64_MAX-region.address) return false;
        image_size_=std::max(image_size_,region.address-base_+region.bytes.size());
    }
    for (const auto& symbol:stock.exports) {
        const auto [it,inserted]=names_.emplace(symbol.name,&symbol);
        if (!inserted && it->second && (it->second->address!=symbol.address ||
            it->second->size!=symbol.size || it->second->type!=symbol.type))
            it->second=nullptr;
        const auto [addr,first]=addresses_.emplace(symbol.address,&symbol);
        if (!first && (symbol.size>addr->second->size ||
            (symbol.size==addr->second->size && symbol.name<addr->second->name))) addr->second=&symbol;
        // libc/libdl imports, data and guessed offsets never enter the verified
        // stock export table. A real stock JNI entry is a function just like a
        // C++ export; its spelling is not a reason to reject it.
        if (verified_function(symbol,stock)) hook_entries_.try_emplace(symbol.address,&symbol);
    }
    std::fprintf(stdout,"stock_symbol_index sha256=%s build_id=%s exports=%zu gameplay_entries=%zu\n",
                 stock.stock_sha256.c_str(),stock.stock_build_id.c_str(),stock.exports.size(),hook_entries_.size());
    for (const auto& module:modules) {
        auto& owner=owners_.emplace_back();
        for (const auto& region:module.regions)
            if (region.flags&1) owner.push_back({region.address,region.address+region.bytes.size()});
    }
    std::array<std::uint8_t,128> data{};
    std::copy_n(library_name,sizeof library_name,data.begin());
    std::copy_n(support_text,sizeof support_text,data.begin()+32);
    if (!guest_.map_region(guest_text,0x1000,{true,false,false},data.data(),data.size()) ||
        !guest_.map_region(callback_page,callback_bytes,{true,true,false})) return false;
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

void GameplayHooks::rejected(std::string_view reason,std::string_view name) {
    if (failures_reported_>=32) return;
    ++failures_reported_;
    std::string label(name.substr(0,256));
    for (char& c:label)
        if (static_cast<unsigned char>(c)<32 || c==127) c='?';
    std::fprintf(stderr,"Swordfare: hook rejected (%.*s)%s%s\n",
        static_cast<int>(reason.size()),reason.data(),label.empty()?"":": ",label.c_str());
    if (failures_reported_==32) std::fprintf(stderr,"Swordfare: further hook failures omitted\n");
}

std::optional<Word> GameplayHooks::install(Word target,Word replacement,Word old,Word callback) {
    const auto caller=owner(guest_.read_register(30));
    const auto module=caller?caller:active_;
    const auto symbol=at(target,true);
    if (!symbol) {rejected("not a verified stock executable function entry");return {};}
    const auto fail=[&](std::string_view why)->std::optional<Word>{
        rejected(why,symbol->name);return {};
    };
    if (!module || owner(replacement)!=module || (callback && owner(callback)!=module))
        return fail("replacement or callback is outside its guest module");
    if (used_==records_.size()) return fail("guest hook budget exhausted");
    if (old && (old%alignof(Word) || !guest_.can_write(old,sizeof(Word))))
        return fail("original-function output is not writable or aligned");
    const auto original=guest_.install_guest_detour(target,replacement);
    if (!original) return fail("guest detour rejected (duplicate, invalid entry, or continuation budget)");
    const Word handle=handle_start+used_*handle_stride, buffer=callback_page+used_*callback_stride;
    if (old && !word(guest_,old,*original)) {
        guest_.remove_guest_detour(*original);
        return fail("could not write original-function output");
    }
    if (callback &&
        (!word(guest_,buffer,handle) || !word(guest_,buffer+8,guest_text) ||
         !word(guest_,buffer+16,target) || !word(guest_,buffer+24,symbol->size) ||
         !guest_.schedule_callback(callback,{buffer},[handle](auto& g){return g.write_register(0,handle);}))) {
        guest_.remove_guest_detour(*original);
        if (old) word(guest_,old,0);
        return fail("completion callback could not be scheduled");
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
        return ret(sym && (!size || word(guest,size,sym->size)) ? sym->address : 0);
    };
    const auto record_for=[&](Word handle)->Record*{
        if (handle<handle_start || (handle-handle_start)%handle_stride) return nullptr;
        const auto idx=(handle-handle_start)/handle_stride;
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
        case Op::file_size: return ret(live_handle(a[0]) ? file_size_ : 0);
        case Op::path_at: return ret(inside(a[0]) && a[1] && guest.write(a[1],library_name,sizeof library_name));
        case Op::mapping:
            if (static_cast<std::uint32_t>(a[1])!=UINT32_MAX || !lib(a[0])) return ret(0);
            if ((a[2] && !guest.write(a[2],library_name,sizeof library_name)) ||
                (a[3] && !word(guest,a[3],image_size_))) return ret(0);
            return ret(base_);
        case Op::symbol: return live_handle(a[0]) ? resolve_named(a[1],a[2]) : ret(0);
        case Op::symbol_at: return inside(a[0]) ? resolve_named(a[1],a[2]) : ret(0);
        case Op::address: {
            const auto sym=at(a[0]);
            return ret(sym && (!a[3] || (sym->name.size()<256 && guest.can_write(a[3],sym->name.size()+1))) &&
                (!a[1] || word(guest,a[1],sym->address)) &&
                (!a[2] || word(guest,a[2],sym->size)) &&
                (!a[3] || guest.write(a[3],sym->name.data(),sym->name.size()+1)));
        }
        case Op::hook: return ret(install(a[0],a[1],a[2],0).value_or(0));
        case Op::hook_addr: return ret(a64(a[4]) ? install(a[0],a[1],a[2],0).value_or(0) : 0);
        case Op::hook_named: {
            const auto requested=string(guest,a[1]);
            if (!lib(a[0])) {rejected("image is not the loaded stock game",requested);return ret(0);}
            const auto symbol=named(requested);
            if (!symbol || symbol->type!=2 || symbol->size<4 || !at(symbol->address,true)) {
                rejected("name is not a verified stock executable function",requested);return ret(0);
            }
            return ret(install(symbol->address,a[2],a[3],a[4]).value_or(0));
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
                if (records_[i].live && records_[i].target==a[0]) { latest=handle_start+handle_stride*i; ++total; }
            return ret(op==Op::last?latest:total);
        }
        case Op::ordinal: case Op::previous: case Op::next: {
            const auto record=record_for(a[0]);
            if (!record) return ret(0);
            Word ordinal=0,previous=0;
            bool found=false;
            for (std::size_t i=0;i<used_;++i) {
                if (!records_[i].live || records_[i].target!=record->target) continue;
                const auto handle=handle_start+handle_stride*i;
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
