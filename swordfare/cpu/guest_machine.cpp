#include "guest_machine.h"

#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/exclusive_monitor.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include <iterator>
#include <map>
#include <optional>
#include <type_traits>
#include <thread>
#include <utility>
#include <vector>

namespace swordfare::cpu {
namespace {

using Dynarmic::A64::Exception;
using Dynarmic::A64::Jit;
using Dynarmic::A64::VAddr;
using Dynarmic::A64::Vector;
constexpr std::uint32_t gate_instruction = 0xd4200000; // BRK #0, synthetic gate, not guest code
constexpr std::uint64_t guest_limit = 1ull << 48;
constexpr VAddr callback_return = GuestMachine::return_address + 4;
constexpr VAddr reserved_end = GuestMachine::import_end;
constexpr VAddr detour_begin = GuestMachine::import_begin + 0x8000;
constexpr VAddr pristine_begin = detour_begin + GuestMachine::max_guest_detours * 4;
constexpr VAddr detour_end = pristine_begin + GuestMachine::max_guest_detours * 4;
static_assert(GuestMachine::import_begin <= detour_begin && detour_begin < pristine_begin &&
              pristine_begin < detour_end && detour_end <= GuestMachine::import_end,
              "guest detour tokens must occupy distinct slots inside the import arena");
constexpr std::size_t import_trace_capacity = 24;
constexpr std::size_t pc_sample_capacity = 512;
constexpr std::size_t page_bits = 12;
constexpr std::size_t table_address_bits = 32;
constexpr VAddr page_size = VAddr{1} << page_bits;
constexpr VAddr table_limit = VAddr{1} << table_address_bits;
constexpr std::size_t page_count = table_limit / page_size;

enum class Access { read, write, execute };

bool range_valid(VAddr base, std::size_t size) {
    return base < guest_limit && size <= guest_limit - base;
}

} // namespace

struct GuestMachine::Impl final : Dynarmic::A64::UserCallbacks {
    struct Region {
        Permissions permissions;
        std::vector<std::uint8_t> bytes;
        std::uint64_t allocation=0; // zero means immutable runner/ELF mapping.
    };

    // Cached permission-checked views. Dynamic mutation drops all views
    // before any backing page can be destroyed or moved.
    struct View {
        VAddr begin = 0;
        VAddr end = 0;
        std::uint8_t* bytes = nullptr;
        bool contains(VAddr addr) const { return addr >= begin && addr < end; }
    };
    std::map<VAddr, std::unique_ptr<Region>> regions;
    mutable std::array<View, 3> views{};
    std::size_t anonymous_size=0;
    std::uint64_t next_allocation=1;

    void vm_changed() {
        views={};
        monitor.Clear();
        jit->ClearExclusiveState();
        // A compiled block can span adjoining pages; discard translations
        // before resuming a guest after permission, lifetime or address changes.
        jit->ClearCache();
        cache_pending=true;
    }

    static std::optional<VAddr> rounded(VAddr size) {
        if (!size || size>vm_end-vm_begin) return {};
        return (size+page_size-1)&~(page_size-1);
    }

    static bool vm_range(VAddr base,VAddr size) {
        return base>=vm_begin && base<vm_end && !(base&(page_size-1)) && size<=vm_end-base;
    }

    VAddr first_fit(VAddr length) const {
        auto cursor=vm_begin;
        for (auto it=regions.lower_bound(vm_begin);it!=regions.end() && it->first<vm_end;++it) {
            if (cursor<=it->first && length<=it->first-cursor) return cursor;
            cursor=std::max(cursor,it->first+it->second->bytes.size());
        }
        return vm_range(cursor,length) ? cursor : 0;
    }

    bool vacant(VAddr base,VAddr length) const {
        const auto next=regions.lower_bound(base);
        return next==regions.end() || next->first>=base+length;
    }

    bool stage_pages(std::map<VAddr,std::unique_ptr<Region>>& staged,VAddr base,VAddr size,
                     Permissions perms,std::uint64_t id) {
        try {
            for (VAddr page=base;page<base+size;page+=page_size)
                staged.emplace(page,std::make_unique<Region>(Region{perms,std::vector<std::uint8_t>(page_size),id}));
        } catch (const std::bad_alloc&) { return false; }
        return true;
    }
    std::map<VAddr, Import> imports;
    struct Detour { VAddr original, replacement; bool enabled=true; };
    std::map<VAddr,std::vector<Detour>> detours;
    // Continuations remain callable until guest teardown, even after deletion.
    std::vector<VAddr> original_entries;
    std::optional<VAddr> original_step;
    bool cache_pending=false;
    Dynarmic::ExclusiveMonitor monitor{1};
    // The JIT is destroyed first, before the stable owning table or buffers.
    std::vector<void*> rw_pages;
    std::unique_ptr<Jit> jit;
    std::uint64_t tls = 0;
    std::uint64_t tls_readonly = 0;
    VAddr stack_top = 0;
    std::uint64_t ticks = 0;
    std::uint64_t start_ticks = 0;
    std::uint64_t profile_slice = 0;
    std::uint64_t profile_ticks_left = UINT64_MAX;
    std::uint64_t profile_samples = 0;
    std::map<VAddr, ImportTime> import_times;
    std::size_t profile_next = 0;
    std::size_t profile_retained = 0;
    std::array<VAddr, pc_sample_capacity> profile_pcs{};
    std::optional<VAddr> gate;
    std::optional<CallStatus> stop;
    VAddr fault_address = 0;
    std::optional<VAddr> fault_pc;
    std::array<ImportTransition, import_trace_capacity> import_trace{};
    std::size_t import_trace_next = 0;
    std::size_t import_trace_size = 0;
    bool running = false;
    bool dispatching = false;
    struct Scheduled { VAddr entry; std::array<std::uint64_t, 8> args; Import finish; };
    struct Continuation { VAddr link; VAddr stack; Import finish; };
    std::optional<Scheduled> scheduled;
    std::vector<Continuation> continuations;
    static constexpr std::uint64_t quantum = 10'000;
    VAddr active_id = 1;
    VAddr errno_ptr = 0, last_worker = 0;
    std::uint64_t slice_left = UINT64_MAX;
    bool retry = false;
    struct Thread {
        VAddr pc = 0, sp = 0, tls = 0, errno_ptr = 0;
        std::array<std::uint64_t,31> regs{};
        std::array<Dynarmic::A64::Vector,32> vecs{};
        std::uint32_t pstate = 0, fpcr = 0, fpsr = 0;
        std::vector<Continuation> frames;
        std::optional<VAddr> result, exit_value;
        Import on_exit;
    };
    std::map<VAddr,Thread> workers;
    std::map<VAddr,std::optional<GuestMachine::WaitClock::time_point>> parked;

    void expire_waits() {
        if (parked.empty()) return;
        const auto now=GuestMachine::WaitClock::now();
        for (auto it=parked.begin();it!=parked.end();) {
            if (it->second && *it->second<=now) it=parked.erase(it);
            else ++it;
        }
    }

    void save(Thread& state) {
        state.pc=jit->GetPC(); state.sp=jit->GetSP();
        state.tls=tls; state.errno_ptr=errno_ptr;
        state.regs=jit->GetRegisters(); state.vecs=jit->GetVectors();
        state.pstate=jit->GetPstate(); state.fpcr=jit->GetFpcr(); state.fpsr=jit->GetFpsr();
        state.frames=std::move(continuations);
    }
    void restore(VAddr id, Thread& state) {
        active_id=id; tls=state.tls; errno_ptr=state.errno_ptr;
        jit->SetPC(state.pc); jit->SetSP(state.sp);
        jit->SetRegisters(state.regs); jit->SetVectors(state.vecs);
        jit->SetPstate(state.pstate); jit->SetFpcr(state.fpcr); jit->SetFpsr(state.fpsr);
        continuations=std::move(state.frames);
        gate.reset(); stop.reset(); fault_pc.reset(); fault_address=0;
        monitor.Clear(); jit->ClearExclusiveState();
    }
    auto next_worker() {
        expire_waits();
        auto it=workers.upper_bound(last_worker);
        for (std::size_t count=0;count<workers.size();++count,++it) {
            if (it==workers.end()) it=workers.begin();
            if (!it->second.result && !parked.count(it->first)) return it;
        }
        return workers.end();
    }


    explicit Impl(bool enable_rw_page_table) : rw_pages(enable_rw_page_table ? page_count : 0) {
        Dynarmic::A64::UserConfig config{};
        config.callbacks = this;
        config.global_monitor = &monitor;
        config.check_halt_on_memory_access = true;
        if (!rw_pages.empty()) {
            config.page_table = rw_pages.data();
            config.page_table_address_space_bits = table_address_bits;
            config.silently_mirror_page_table = false;
            config.detect_misaligned_access_via_page_table = 8 | 16 | 32 | 64 | 128;
            config.only_detect_misalignment_via_page_table_on_page_boundary = true;
            // Do not enable fastmem, page pointer masking, absolute offsets,
            // or fast inline exclusives.
        }
        config.tpidr_el0 = &tls;
        config.tpidrro_el0 = &tls_readonly;
        jit = std::make_unique<Jit>(config);
    }

    void publish_rw_pages(VAddr base, Region& region) noexcept {
        const auto& permission = region.permissions;
        if (rw_pages.empty() || base >= table_limit || !permission.read ||
            !permission.write || permission.execute)
            return;
        const auto end = std::min(base + region.bytes.size(), table_limit);
        const auto first = (base + page_size - 1) & ~(page_size - 1);
        for (VAddr page = first; page + page_size <= end; page += page_size)
            rw_pages[page / page_size] = region.bytes.data() + (page - base);
    }

    View find_view(VAddr addr, Access access) const {
        auto& cached = views[static_cast<std::size_t>(access)];
        if (cached.contains(addr)) return cached;
        auto it = regions.upper_bound(addr);
        if (it == regions.begin()) return {};
        --it;
        const auto begin = it->first;
        const auto& region = *it->second;
        const auto end = begin + region.bytes.size();
        if (addr >= end) return {};
        const auto& p = region.permissions;
        if ((access == Access::read && !p.read) ||
            (access == Access::write && !p.write) ||
            (access == Access::execute && !p.execute))
            return {};
        // The owning map still owns the region; no host pointer leaves this
        // implementation or reaches Dynarmic's guest address space.
        cached = {begin, end, it->second->bytes.data()};
        return cached;
    }

    bool allowed(VAddr addr, std::size_t size, Access access) const {
        if (!range_valid(addr, size)) return false;
        while (size) {
            const auto view = find_view(addr, access);
            if (!view.bytes) return false;
            const auto n = std::min(size, static_cast<std::size_t>(view.end - addr));
            addr += n;
            size -= n;
        }
        return true;
    }

    bool read_bytes(VAddr addr, void* result, std::size_t size, Access access = Access::read) const {
        if (!size) return range_valid(addr, 0);
        if (!result) return false;
        const auto first = find_view(addr, access);
        if (!first.bytes) return false;
        if (size <= first.end - addr) {
            std::memcpy(result, first.bytes + (addr - first.begin), size);
            return true;
        }
        // Cross-region transactions keep all-or-nothing semantics.
        if (!allowed(addr, size, access)) return false;
        auto* out = static_cast<std::uint8_t*>(result);
        while (size) {
            const auto view = find_view(addr, access);
            const auto n = std::min(size, static_cast<std::size_t>(view.end - addr));
            std::memcpy(out, view.bytes + (addr - view.begin), n);
            out += n;
            addr += n;
            size -= n;
        }
        return true;
    }

    bool write_bytes(VAddr addr, const void* source, std::size_t size) {
        if (!size) return range_valid(addr, 0);
        if (!source) return false;
        const auto first = find_view(addr, Access::write);
        if (!first.bytes) return false;
        if (size <= first.end - addr) {
            std::memcpy(first.bytes + (addr - first.begin), source, size);
            return true;
        }
        if (!allowed(addr, size, Access::write)) return false;
        auto* in = static_cast<const std::uint8_t*>(source);
        while (size) {
            const auto view = find_view(addr, Access::write);
            const auto n = std::min(size, static_cast<std::size_t>(view.end - addr));
            std::memcpy(view.bytes + (addr - view.begin), in, n);
            in += n;
            addr += n;
            size -= n;
        }
        return true;
    }

    void fail(CallStatus status, VAddr addr, std::optional<VAddr> pc = {}) {
        if (!stop) { stop = status; fault_address = addr; fault_pc = pc; }
        jit->HaltExecution();
    }

    void fail_data(VAddr addr) {
        if (!stop) { stop = CallStatus::memory_fault; fault_address = addr; }
        // With check_halt_on_memory_access this flag makes Dynarmic store the
        // actual guest load/store PC before returning from Run().
        jit->HaltExecution(Dynarmic::HaltReason::MemoryAbort);
    }

    void trace_import(VAddr address, VAddr caller_lr) {
        import_trace[import_trace_next] = {address, caller_lr};
        import_trace_next = (import_trace_next + 1) % import_trace.size();
        import_trace_size = std::min(import_trace_size + 1, import_trace.size());
    }

    template<class T> static T from_le(const std::uint8_t* bytes) {
        static_assert(std::is_unsigned_v<T>);
        T value{};
        for (std::size_t i = 0; i < sizeof(T); ++i)
            value |= static_cast<T>(static_cast<std::uint64_t>(bytes[i]) << (8 * i));
        return value;
    }

    template<class T> static void to_le(T value, std::uint8_t* bytes) {
        static_assert(std::is_unsigned_v<T>);
        for (std::size_t i = 0; i < sizeof(T); ++i)
            bytes[i] = static_cast<std::uint8_t>(value >> (8 * i));
    }

    template<class T> T load(VAddr addr) {
        std::array<std::uint8_t, sizeof(T)> bytes{};
        if (stop) return {};
        if (!read_bytes(addr, bytes.data(), bytes.size())) {
            fail_data(addr);
            return {};
        }
        return from_le<T>(bytes.data());
    }

    template<class T> void store(VAddr addr, T value) {
        if (stop) return;
        std::array<std::uint8_t, sizeof(T)> bytes{};
        to_le(value, bytes.data());
        if (!write_bytes(addr, bytes.data(), bytes.size()))
            fail_data(addr);
    }

    template<class T> bool store_exclusive(VAddr addr, T value, T expected) {
        if (stop) return false;
        if (!allowed(addr, sizeof(T), Access::write)) {
            fail_data(addr);
            return false;
        }
        if (load<T>(addr) != expected || stop) return false;
        store(addr, value);
        return !stop;
    }

    bool MemoryWriteExclusive8(VAddr a, std::uint8_t value, std::uint8_t expected) override {
        return store_exclusive(a, value, expected);
    }
    bool MemoryWriteExclusive16(VAddr a, std::uint16_t value, std::uint16_t expected) override {
        return store_exclusive(a, value, expected);
    }
    bool MemoryWriteExclusive32(VAddr a, std::uint32_t value, std::uint32_t expected) override {
        return store_exclusive(a, value, expected);
    }
    bool MemoryWriteExclusive64(VAddr a, std::uint64_t value, std::uint64_t expected) override {
        return store_exclusive(a, value, expected);
    }
    bool MemoryWriteExclusive128(VAddr a, Vector value, Vector expected) override {
        if (stop) return false;
        if (!allowed(a, 16, Access::write)) {
            fail_data(a);
            return false;
        }
        if (MemoryRead128(a) != expected || stop) return false;
        MemoryWrite128(a, value);
        return !stop;
    }

    std::optional<VAddr> original_target(VAddr addr) const {
        if (addr<detour_begin || addr>=detour_end || addr%4) return {};
        const auto index=(addr-(addr>=pristine_begin?pristine_begin:detour_begin))/4;
        if (index>=original_entries.size()) return {};
        return original_entries[index];
    }
    const Detour* destination(VAddr target,VAddr before=detour_end) const {
        const auto it=detours.find(target);
        if (it==detours.end()) return nullptr;
        for (auto hook=it->second.rbegin();hook!=it->second.rend();++hook)
            if (hook->enabled && hook->original<before) return &*hook;
        return nullptr;
    }
    void invalidate_code(VAddr addr) {
        jit->InvalidateCacheRange(addr,4);
        cache_pending=true;
    }
    bool is_gate(VAddr addr) const {
        if (addr==return_address || addr==callback_return || imports.count(addr) ||
            original_target(addr)) return true;
        if (original_step==addr || detours.empty()) return false;
        return destination(addr)!=nullptr;
    }

    std::optional<std::uint32_t> MemoryReadCode(VAddr addr) override {
        if (addr % 4) return std::nullopt;
        if (is_gate(addr)) return gate_instruction;
        std::array<std::uint8_t, 4> bytes{};
        if (!read_bytes(addr, bytes.data(), bytes.size(), Access::execute)) return std::nullopt;
        return from_le<std::uint32_t>(bytes.data());
    }

    std::uint8_t MemoryRead8(VAddr a) override { return load<std::uint8_t>(a); }
    std::uint16_t MemoryRead16(VAddr a) override { return load<std::uint16_t>(a); }
    std::uint32_t MemoryRead32(VAddr a) override { return load<std::uint32_t>(a); }
    std::uint64_t MemoryRead64(VAddr a) override { return load<std::uint64_t>(a); }
    Vector MemoryRead128(VAddr a) override {
        if (stop) return {};
        std::array<std::uint8_t, 16> bytes{};
        if (!read_bytes(a, bytes.data(), bytes.size())) {
            fail_data(a);
            return {};
        }
        return {from_le<std::uint64_t>(bytes.data()), from_le<std::uint64_t>(bytes.data() + 8)};
    }

    void MemoryWrite8(VAddr a, std::uint8_t value) override { store(a, value); }
    void MemoryWrite16(VAddr a, std::uint16_t value) override { store(a, value); }
    void MemoryWrite32(VAddr a, std::uint32_t value) override { store(a, value); }
    void MemoryWrite64(VAddr a, std::uint64_t value) override { store(a, value); }
    void MemoryWrite128(VAddr a, Vector value) override {
        if (stop) return;
        std::array<std::uint8_t, 16> bytes{};
        to_le(value[0], bytes.data());
        to_le(value[1], bytes.data() + 8);
        if (!write_bytes(a, bytes.data(), bytes.size())) fail_data(a);
    }

    void InterpreterFallback(VAddr addr, std::size_t) override {
        fail(CallStatus::unsupported_instruction, addr, addr);
    }
    void CallSVC(std::uint32_t) override { fail(CallStatus::guest_exception, jit->GetPC()); }

    void ExceptionRaised(VAddr addr, Exception exception) override {
        if (exception == Exception::Breakpoint && is_gate(addr) && !stop) {
            gate = addr;
            jit->HaltExecution();
        } else if (exception == Exception::NoExecuteFault) {
            fail(CallStatus::memory_fault, addr, addr);
        } else {
            fail(CallStatus::guest_exception, addr, addr);
        }
    }

    void record_sample(VAddr pc) {
        if (is_gate(pc)) return;
        if (profile_samples != UINT64_MAX) ++profile_samples;
        profile_pcs[profile_next] = pc;
        profile_next = (profile_next + 1) % profile_pcs.size();
        profile_retained = std::min(profile_retained + 1, profile_pcs.size());
    }

    void AddTicks(std::uint64_t used) override {
        ticks -= std::min(used, ticks);
        if (slice_left != UINT64_MAX) slice_left -= std::min(used, slice_left);
        if (profile_slice) profile_ticks_left -= std::min(used, profile_ticks_left);
    }
    std::uint64_t GetTicksRemaining() override { return std::min({ticks, profile_ticks_left, slice_left}); }
    std::uint64_t GetCNTPCT() override { return start_ticks - ticks; }
};

GuestMachine::GuestMachine() : GuestMachine(false) {}
GuestMachine::GuestMachine(bool enable_rw_page_table)
    : impl_(std::make_unique<Impl>(enable_rw_page_table)) {}
GuestMachine::~GuestMachine() = default;

bool GuestMachine::map_region(Address base, std::size_t size, Permissions permissions,
                              const std::uint8_t* bytes, std::size_t byte_count) {
    if (impl_->running || !size || !range_valid(base, size) ||
        (permissions.write && permissions.execute) ||
        (base < reserved_end && base + size > return_address) ||
        (base < vm_end && base + size > vm_begin) ||
        byte_count > size || (byte_count && !bytes))
        return false;
    auto next = impl_->regions.lower_bound(base);
    if ((next != impl_->regions.end() && base + size > next->first) ||
        (next != impl_->regions.begin() &&
         base - std::prev(next)->first < std::prev(next)->second->bytes.size()))
        return false;
    try {
        auto region = std::make_unique<Impl::Region>(Impl::Region{permissions, std::vector<std::uint8_t>(size)});
        if (byte_count) std::memcpy(region->bytes.data(), bytes, byte_count);
        const auto inserted = impl_->regions.emplace(base, std::move(region));
        impl_->publish_rw_pages(base, *inserted.first->second);
    } catch (const std::exception&) {
        return false;
    }
    impl_->jit->ClearCache();
    impl_->cache_pending=true;
    return true;
}

GuestMachine::VmResult GuestMachine::map_anonymous(Address hint,Address size,Permissions p,bool fixed) {
    auto& m=*impl_;
    if (m.running && !m.dispatching) return {0,VmError::busy};
    if (p.write && p.execute) return {0,VmError::protection};
    const auto n=m.rounded(size);
    if (!n) return {0,VmError::invalid};
    if (fixed) {
        if (!m.vm_range(hint,*n)) return {0,VmError::invalid};
        if (!m.vacant(hint,*n)) return {0,VmError::exists};
    } else {
        hint&=~(page_size-1);
        if (!m.vm_range(hint,*n) || !m.vacant(hint,*n)) hint=m.first_fit(*n);
    }
    if (!hint || *n>vm_budget-m.anonymous_size || !m.next_allocation) return {0,VmError::no_memory};
    decltype(m.regions) staged;
    if (!m.stage_pages(staged,hint,*n,p,m.next_allocation)) return {0,VmError::no_memory};
    ++m.next_allocation;
    m.regions.merge(staged); // non-overlapping; node transfer can't allocate
    m.anonymous_size+=*n;
    m.vm_changed();
    return {hint,VmError::none};
}

GuestMachine::VmError GuestMachine::unmap_anonymous(Address base,Address size) {
    auto& m=*impl_;
    if (m.running && !m.dispatching) return VmError::busy;
    const auto n=m.rounded(size);
    if (!n || !m.vm_range(base,*n)) return VmError::invalid;
    auto first=m.regions.lower_bound(base),last=m.regions.lower_bound(base+*n);
    if (first==last) return VmError::none; // Linux munmap tolerates holes.
    m.vm_changed();
    for (auto it=first;it!=last;++it) m.anonymous_size-=it->second->bytes.size();
    m.regions.erase(first,last);
    return VmError::none;
}

GuestMachine::VmError GuestMachine::protect_anonymous(Address base,Address size,Permissions p) {
    auto& m=*impl_;
    if (m.running && !m.dispatching) return VmError::busy;
    if (p.write && p.execute) return VmError::protection;
    if (!size) return m.vm_range(base,0) ? VmError::none : VmError::invalid;
    const auto n=m.rounded(size);
    if (!n || !m.vm_range(base,*n)) return VmError::invalid;
    auto first=m.regions.lower_bound(base),it=first;
    for (Address page=base;page<base+*n;++it,page+=page_size)
        if (it==m.regions.end() || it->first!=page) return VmError::no_memory;
    for (auto pos=first;pos!=it;++pos) pos->second->permissions=p;
    m.vm_changed();
    return VmError::none;
}

GuestMachine::VmResult GuestMachine::remap_anonymous(Address base,Address old_size,Address new_size,bool may_move) {
    auto& m=*impl_;
    if (m.running && !m.dispatching) return {0,VmError::busy};
    const auto old_n=m.rounded(old_size),new_n=m.rounded(new_size);
    if (!old_n || !new_n || !m.vm_range(base,*old_n)) return {0,VmError::invalid};
    const auto first=m.regions.find(base);
    if (first==m.regions.end()) return {0,VmError::no_memory};
    const auto id=first->second->allocation;
    const auto perm=first->second->permissions;
    auto end=first;
    for (Address page=base;page<base+*old_n;++end,page+=page_size) {
        if (end==m.regions.end() || end->first!=page || end->second->allocation!=id)
            return {0,VmError::no_memory};
        const auto p=end->second->permissions;
        if (p.read!=perm.read || p.write!=perm.write || p.execute!=perm.execute)
            return {0,VmError::invalid};
    }
    if (*new_n<=*old_n)
        return {base,*new_n==*old_n?VmError::none:unmap_anonymous(base+*new_n,*old_n-*new_n)};
    const auto delta=*new_n-*old_n;
    if (delta>vm_budget-m.anonymous_size) return {0,VmError::no_memory};
    const bool inplace=m.vm_range(base,*new_n) && m.vacant(base+*old_n,delta);
    const auto target=inplace?base:may_move?m.first_fit(*new_n):0;
    if (!target) return {0,VmError::no_memory};
    decltype(m.regions) staged;
    if (!m.stage_pages(staged,target+*old_n,delta,perm,id)) return {0,VmError::no_memory};
    m.vm_changed();
    if (!inplace) {
        for (Address page=0;page<*old_n;page+=page_size) {
            auto node=m.regions.extract(base+page);
            node.key()=target+page;
            staged.insert(std::move(node));
        }
    }
    m.regions.merge(staged);
    m.anonymous_size+=delta;
    return {target,VmError::none};
}

std::size_t GuestMachine::anonymous_bytes() const noexcept {return impl_->anonymous_size;}

bool GuestMachine::read(Address address, void* bytes, std::size_t size) const {
    return impl_->read_bytes(address, bytes, size);
}

bool GuestMachine::write(Address address, const void* bytes, std::size_t size) {
    return impl_->write_bytes(address, bytes, size);
}

bool GuestMachine::can_write(Address address, std::size_t size) const {
    return impl_->allowed(address, size, Access::write);
}
bool GuestMachine::can_execute(Address address,std::size_t size) const {
    return address%4==0 && impl_->allowed(address,size,Access::execute);
}


bool GuestMachine::configure_thread(Address stack_top, Address tls) {
    if (impl_->running || stack_top < 16 || stack_top % 16 ||
        !impl_->allowed(stack_top - 16, 16, Access::write) ||
        !impl_->allowed(stack_top - 16, 16, Access::read) ||
        (tls && (!impl_->allowed(tls, 1, Access::read) || !impl_->allowed(tls, 1, Access::write))))
        return false;
    impl_->stack_top = stack_top;
    impl_->tls = tls;
    return true;
}

bool GuestMachine::start_thread(Address id, Address entry, Address arg, Address stack_top,
                                Address tls, Address errno_ptr, Import on_exit) {
    auto& m=*impl_;
    if (!m.dispatching || id<=1 || m.workers.size()>=16 || entry%4 ||
        !m.allowed(entry,4,Access::execute) || stack_top<16 || stack_top%16 ||
        !m.allowed(stack_top-16,16,Access::write) || !m.allowed(tls,48,Access::write) ||
        !m.allowed(errno_ptr,4,Access::write)) return false;
    Impl::Thread worker;
    worker.pc=entry;worker.sp=stack_top;worker.tls=tls;worker.errno_ptr=errno_ptr;
    worker.regs[0]=arg;worker.regs[30]=return_address;
    worker.fpcr=m.jit->GetFpcr(); worker.on_exit=std::move(on_exit);
    if (!m.workers.emplace(id,std::move(worker)).second) return false;
    if (m.slice_left==UINT64_MAX) m.slice_left=Impl::quantum;
    return true;
}

GuestMachine::Address GuestMachine::current_thread() const noexcept { return impl_->active_id; }
GuestMachine::Address GuestMachine::errno_address(Address fallback) const noexcept {
    return impl_->errno_ptr ? impl_->errno_ptr : fallback;
}
bool GuestMachine::retry_import_after_yield() {
    auto& m=*impl_;
    if (!m.running || !m.dispatching || m.retry || m.scheduled) return false;
    m.retry=true;
    return true;
}
bool GuestMachine::park_import(std::optional<WaitClock::time_point> deadline) {
    auto& m=*impl_;
    if (!m.running || !m.dispatching || m.retry || m.scheduled) return false;
    if (!m.parked.emplace(m.active_id,deadline).second) return false;
    m.retry=true;
    return true;
}
void GuestMachine::wake_thread(Address id) {
    impl_->parked.erase(id);
}
bool GuestMachine::thread_pending(Address id) const noexcept {
    const auto it=impl_->workers.find(id);
    return it!=impl_->workers.end() && !it->second.result;
}
std::optional<GuestMachine::Address> GuestMachine::thread_result(Address id) const noexcept {
    const auto it=impl_->workers.find(id);
    return it==impl_->workers.end() ? std::nullopt : it->second.result;
}
bool GuestMachine::release_thread(Address id) {
    if (id==impl_->active_id || !thread_result(id)) return false;
    impl_->parked.erase(id);
    return impl_->workers.erase(id)!=0;
}

bool GuestMachine::bind_import(Address address, Import fn) {
    if (impl_->running || !fn || address < import_begin || address >= import_end || address % 4 ||
        (address>=detour_begin && address<detour_end))
        return false;
    if (!impl_->imports.emplace(address, std::move(fn)).second) return false;
    impl_->jit->ClearCache();
    impl_->cache_pending=true;
    return true;
}

std::optional<GuestMachine::Address> GuestMachine::install_guest_detour(Address target, Address replacement) {
    auto& m=*impl_;
    // Detour continuation tokens outlive individual hooks. Only immutable
    // runner/ELF mappings may be endpoints; a recycled VM address must not
    // inherit a token referring to its previous contents.
    const auto dynamic=[](Address address){return address>=vm_begin && address<vm_end;};
    if ((m.running && !m.dispatching) || target%4 || replacement%4 || target==replacement ||
        dynamic(target) || dynamic(replacement) ||
        m.original_entries.size()>=max_guest_detours ||
        !m.allowed(target,4,Access::execute) || !m.allowed(replacement,4,Access::execute))
        return {};
    auto& chain=m.detours[target];
    if (std::any_of(chain.begin(),chain.end(),[replacement](const auto& h){return h.replacement==replacement;}))
        return {};
    const auto original=detour_begin+4*m.original_entries.size();
    m.original_entries.push_back(target);
    try { chain.push_back(Impl::Detour{original,replacement}); }
    catch (...) { m.original_entries.pop_back(); throw; }
    m.invalidate_code(target);
    return original;
}

bool GuestMachine::set_guest_detour_enabled(Address original, bool enabled) {
    auto& m=*impl_;
    if (m.running && !m.dispatching) return false;
    const auto target=m.original_target(original);
    if (!target) return false;
    const auto it=m.detours.find(*target);
    if (it==m.detours.end()) return false;
    auto hook=std::find_if(it->second.begin(),it->second.end(),[original](const auto& h){return h.original==original;});
    if (hook==it->second.end()) return false;
    if (hook->enabled!=enabled) {
        hook->enabled=enabled;
        m.invalidate_code(*target);
    }
    return true;
}

bool GuestMachine::remove_guest_detour(Address original) {
    auto& m=*impl_;
    if (m.running && !m.dispatching) return false;
    const auto target=m.original_target(original);
    if (!target) return false;
    const auto it=m.detours.find(*target);
    if (it==m.detours.end()) return false;
    auto& chain=it->second;
    const auto hook=std::find_if(chain.begin(),chain.end(),[original](const auto& h){return h.original==original;});
    if (hook==chain.end()) return false;
    chain.erase(hook);
    if (chain.empty()) m.detours.erase(it);
    m.invalidate_code(*target);
    return true;
}

std::optional<GuestMachine::Address> GuestMachine::pristine_guest_entry(Address original) const {
    if (original>=pristine_begin || !impl_->original_target(original)) return {};
    return pristine_begin+original-detour_begin;
}

bool GuestMachine::schedule_callback(Address entry, std::array<std::uint64_t, 8> args,
                                     Import finish) {
    auto& m = *impl_;
    if (!m.running || !m.dispatching || m.scheduled || m.retry || !finish || entry % 4 ||
        !m.allowed(entry, 4, Access::execute) || m.continuations.size() >= 64)
        return false;
    m.scheduled.emplace(Impl::Scheduled{entry, args, std::move(finish)});
    return true;
}

std::uint64_t GuestMachine::read_register(std::size_t index) const {
    return index < 31 ? impl_->jit->GetRegister(index) : 0;
}

bool GuestMachine::write_register(std::size_t index, std::uint64_t value) {
    if (index >= 31) return false;
    impl_->jit->SetRegister(index, value);
    return true;
}

std::uint32_t GuestMachine::read_float_bits(std::size_t index) const {
    return static_cast<std::uint32_t>(read_double_bits(index));
}

std::uint64_t GuestMachine::read_double_bits(std::size_t index) const {
    return index < 32 ? impl_->jit->GetVector(index)[0] : 0;
}

bool GuestMachine::write_float_bits(std::size_t index, std::uint32_t value) {
    return write_double_bits(index, value);
}

bool GuestMachine::write_double_bits(std::size_t index, std::uint64_t value) {
    if (index >= 32) return false;
    impl_->jit->SetVector(index, {value, 0});
    return true;
}

GuestMachine::Address GuestMachine::stack_pointer() const { return impl_->jit->GetSP(); }

std::vector<ImportTransition> GuestMachine::recent_imports() const {
    const auto& m = *impl_;
    std::vector<ImportTransition> result;
    result.reserve(m.import_trace_size);
    const auto begin = (m.import_trace_next + m.import_trace.size() - m.import_trace_size) % m.import_trace.size();
    for (std::size_t i = 0; i < m.import_trace_size; ++i)
        result.push_back(m.import_trace[(begin + i) % m.import_trace.size()]);
    return result;
}

bool GuestMachine::set_profile_slice(std::uint64_t guest_ticks) {
    if (impl_->running) return false;
    impl_->profile_slice = guest_ticks;
    return true;
}

PcProfile GuestMachine::recent_pc_profile() const {
    const auto& m = *impl_;
    PcProfile result{m.profile_samples, m.profile_retained, {}};
    std::map<VAddr, std::uint32_t> counts;
    const auto begin = (m.profile_next + m.profile_pcs.size() - m.profile_retained) % m.profile_pcs.size();
    for (std::size_t i = 0; i < m.profile_retained; ++i)
        ++counts[m.profile_pcs[(begin + i) % m.profile_pcs.size()]];
    result.sites.reserve(counts.size());
    for (const auto& [pc, count] : counts) result.sites.push_back({pc, count});
    std::sort(result.sites.begin(), result.sites.end(), [](const auto& a, const auto& b) {
        return a.count != b.count ? a.count > b.count : a.pc < b.pc;
    });
    return result;
}

std::vector<ImportTime> GuestMachine::recent_import_times() const {
    std::vector<ImportTime> rows;
    for (const auto& row : impl_->import_times) rows.push_back(row.second);
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return a.nanoseconds > b.nanoseconds;
    });
    return rows;
}

CallResult GuestMachine::call(Address entry, std::array<std::uint64_t, 8> args,
                               std::uint64_t tick_budget,
                               std::array<std::uint64_t, 8> scalar_fp_bits) {
    auto& m = *impl_;
    if (m.running) return {CallStatus::busy, 0, entry};
    m.import_trace_next = m.import_trace_size = 0;
    m.profile_samples = m.profile_next = m.profile_retained = 0;
    if (m.profile_slice || !m.import_times.empty()) m.import_times.clear();
    m.profile_ticks_left = m.profile_slice ? m.profile_slice : UINT64_MAX;
    if (!m.stack_top) return {CallStatus::invalid_thread, 0, entry};
    if (entry % 4 || (!m.allowed(entry, 4, Access::execute) && !m.original_target(entry)))
        return {CallStatus::invalid_entry, 0, entry, entry};
    if (!tick_budget) return {CallStatus::tick_limit, 0, entry};

    m.running = true;
    struct RunningGuard {
        bool& running;
        ~RunningGuard() { running = false; }
    } guard{m.running};
    m.scheduled.reset();
    m.continuations.clear();
    m.dispatching = false;
    m.jit->Reset();
    // Dynarmic Reset clears its CPU halt flag, which may be carrying an
    // invalidation queued between calls. Reissue it before the next Run.
    if (m.cache_pending) m.jit->ClearCache();
    m.monitor.Clear();
    m.stop.reset();
    m.gate.reset();
    m.fault_address = 0;
    m.fault_pc.reset();
    m.ticks = m.start_ticks = tick_budget;
    m.jit->SetPC(entry);
    m.jit->SetSP(m.stack_top);
    for (std::size_t i = 0; i < args.size(); ++i) m.jit->SetRegister(i, args[i]);
    for (std::size_t i = 0; i < scalar_fp_bits.size(); ++i)
        m.jit->SetVector(i, {scalar_fp_bits[i], 0});
    m.jit->SetRegister(30, return_address);

    Impl::Thread main;
    std::optional<Address> main_return;
    m.retry=false;
    m.slice_left=m.next_worker()==m.workers.end() ? UINT64_MAX : Impl::quantum;
    const auto reset_slice=[&] {
        m.slice_left=(m.active_id!=1 || m.next_worker()!=m.workers.end()) ? Impl::quantum : UINT64_MAX;
    };
    const auto switch_thread=[&]() {
        if (m.active_id!=1 && main_return) return false; // maintain the frame's worker quantum limit
        for (;;) {
            m.expire_waits();
            if (m.active_id!=1 && !m.parked.count(1)) {
                m.save(m.workers.at(m.active_id));
                m.restore(1,main);
                reset_slice();
                return true;
            }
            const auto next=m.next_worker();
            if (next!=m.workers.end()) {
                if (next->first!=m.active_id) {
                    if (m.active_id==1) m.save(main);
                    else m.save(m.workers.at(m.active_id));
                    m.last_worker=next->first;
                    m.restore(next->first,next->second);
                }
                reset_slice();
                return true;
            }
            const bool resumable=m.active_id==1 ? !main_return :
                !m.workers.at(m.active_id).result;
            if (!m.parked.count(m.active_id) && resumable) return false;
            if (main_return) return false;
            std::optional<WaitClock::time_point> earliest;
            for (const auto& entry:m.parked)
                if (entry.second && (!earliest || *entry.second<*earliest)) earliest=entry.second;
            if (!earliest) return false; // no runnable guest and no external guest event source
            std::this_thread::sleep_until(*earliest);
            m.expire_waits();
            if (m.active_id==1 && !m.parked.count(1)) {
                reset_slice();
                return true;
            }
        }
    };
    const auto finish=[&](CallResult result) {
        if (m.active_id!=1) {
            m.restore(1,main);
        }
        m.parked.erase(1);
        m.retry=false; m.slice_left=UINT64_MAX;
        return result;
    };
    while (m.ticks) {
        m.jit->Run();
        m.cache_pending=false;
        const auto pc = m.jit->GetPC();
        if (m.stop) return finish({*m.stop, 0, m.fault_pc.value_or(pc), m.fault_address});
        if (m.gate == return_address) {
            if (m.active_id==1) {
                main_return=read_register(0);
                if (!switch_thread()) return finish({CallStatus::returned,*main_return,return_address});
            } else {
                auto& worker=m.workers.at(m.active_id);
                if (!worker.exit_value) worker.exit_value=read_register(0);
                if (worker.on_exit) {
                    m.dispatching=true;
                    bool ok=false;
                    try { ok=worker.on_exit(*this); } catch (...) {}
                    m.dispatching=false;
                    if (!ok || m.retry) return finish({CallStatus::import_failed,0,return_address});
                    if (m.scheduled) {
                        auto next=std::move(*m.scheduled);
                        m.scheduled.reset();
                        if (!m.ticks) return finish({CallStatus::tick_limit,0,return_address});
                        --m.ticks;
                        m.continuations.push_back({return_address,m.jit->GetSP(),std::move(next.finish)});
                        for (std::size_t i=0;i<next.args.size();++i) m.jit->SetRegister(i,next.args[i]);
                        m.jit->SetRegister(30,callback_return);
                        m.jit->SetPC(next.entry);
                        m.gate.reset();
                        if (!m.slice_left) {
                            if (switch_thread()) continue;
                            if (main_return) {
                                m.save(worker);
                                return finish({CallStatus::returned,*main_return,return_address});
                            }
                        }
                        continue;
                    }
                }
                worker.result=*worker.exit_value;
                if (main_return) return finish({CallStatus::returned,*main_return,return_address});
                if (!switch_thread()) return finish({CallStatus::thread_deadlock,0,return_address});
            }
            continue;
        }
        if (!m.profile_ticks_left) {
            if (!m.gate) m.record_sample(pc);
            m.profile_ticks_left=m.profile_slice;
        }
        if (!m.gate && !m.slice_left) {
            if (switch_thread()) continue;
            if (main_return) {
                m.save(m.workers.at(m.active_id));
                return finish({CallStatus::returned,*main_return,return_address});
            }
            reset_slice();
            if (m.ticks) continue;
        }
        if (!m.gate && m.profile_slice && m.ticks) continue;
        if (!m.gate || !m.ticks) break;
        const auto address = *m.gate;
        m.gate.reset();
        if (const auto original=m.original_target(address)) {
            --m.ticks;
            if (!m.ticks) break;
            if (address<pristine_begin) {
                if (const auto lower=m.destination(*original,address)) {
                    m.jit->SetPC(lower->replacement);
                    continue;
                }
            }
            // Execute exactly one real instruction at its own PC. No
            // relocator, register scratch convention or writable code page.
            m.original_step=*original;
            m.invalidate_code(*original);
            m.jit->SetPC(*original);
            m.jit->Step();
            m.original_step.reset();
            m.invalidate_code(*original);
            if (m.stop)
                return finish({*m.stop,0,m.fault_pc.value_or(m.jit->GetPC()),m.fault_address});
            if (m.gate)
                return finish({CallStatus::guest_exception,0,*m.gate,*m.gate});
            if (!m.profile_ticks_left) m.profile_ticks_left=m.profile_slice;
            continue;
        }
        if (const auto detour=m.destination(address)) {
            --m.ticks;
            m.jit->SetPC(detour->replacement);
            continue;
        }
        auto link = m.jit->GetRegister(30);
        Import completed;
        if (address == callback_return) {
            if (m.continuations.empty() || m.jit->GetSP() != m.continuations.back().stack)
                return finish({CallStatus::import_failed, 0, address});
            auto frame = std::move(m.continuations.back());
            m.continuations.pop_back();
            link = frame.link;
            completed = std::move(frame.finish);
        } else {
            m.trace_import(address, link);
        }
        --m.ticks; // Also bound chains of host gates.
        if (m.slice_left != UINT64_MAX && m.slice_left) --m.slice_left;
        try {
            m.dispatching = true;
            using Clock = std::chrono::steady_clock;
            const auto started = m.profile_slice ? Clock::now() : Clock::time_point{};
            const bool ok = completed ? completed(*this) : m.imports.at(address)(*this);
            if (m.profile_slice) {
                const auto duration=Clock::now()-started;
                auto& row=m.import_times[address];
                row.gate=address;
                ++row.calls;
                row.nanoseconds+=std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
            }
            m.dispatching = false;
            if (!ok) return finish({CallStatus::import_failed, 0, address});
        } catch (...) {
            return finish({CallStatus::import_failed, 0, address});
        }
        if (m.retry) {
            m.retry=false;
            if (completed) return finish({CallStatus::import_failed,0,address});
            m.jit->SetPC(address);
            if (switch_thread()) continue;
            if (main_return) {
                m.save(m.workers.at(m.active_id));
                return finish({CallStatus::returned,*main_return,return_address});
            }
            return finish({CallStatus::thread_deadlock,0,address});
        }
        if (m.scheduled) {
            auto next = std::move(*m.scheduled);
            m.scheduled.reset();
            m.continuations.push_back({link, m.jit->GetSP(), std::move(next.finish)});
            for (std::size_t i = 0; i < next.args.size(); ++i) m.jit->SetRegister(i, next.args[i]);
            m.jit->SetRegister(30, callback_return);
            m.jit->SetPC(next.entry);
        } else {
            m.jit->SetRegister(30, link);
            m.jit->SetPC(link);
        }
        if (!m.slice_left) {
            if (switch_thread()) continue;
            if (main_return) {
                m.save(m.workers.at(m.active_id));
                return finish({CallStatus::returned,*main_return,return_address});
            }
            reset_slice();
        }
    }
    if (main_return && m.active_id!=1) {
        m.save(m.workers.at(m.active_id));
        return finish({CallStatus::returned,*main_return,return_address});
    }
    return finish({CallStatus::tick_limit, 0, m.jit->GetPC()});
}

} // namespace swordfare::cpu
