#include "guest_machine.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;

namespace {
constexpr std::uint64_t code = 0x10000;
constexpr std::uint64_t stack = 0x20000;
constexpr std::uint64_t tls = 0x21000;
constexpr std::uint64_t atomic_data = tls + 0x20;
constexpr auto import = GuestMachine::import_begin;

bool check(bool pass, const char* label) {
    if (!pass) std::fprintf(stderr, "GuestMachine failed: %s\n", label);
    return pass;
}

bool virtual_memory(bool accelerated) {
    using E=GuestMachine::VmError;
    constexpr auto n=GuestMachine::vm_page_size;
    GuestMachine guest(accelerated);
    constexpr std::array<std::uint32_t,6> machine_code{
        0xf9400000,0xd65f03c0, // ldr x0,[x0]; ret
        0xaa1e03f3,0xd63f0020,0xaa1303fe,0xd65f03c0 // call import, restore LR, return
    };
    if (!check(guest.map_region(code,sizeof machine_code,{true,false,true},
                               reinterpret_cast<const std::uint8_t*>(machine_code.data()),sizeof machine_code) &&
               guest.map_region(stack,n,{true,true,false}) && guest.configure_thread(stack+n),
               "VM test mappings")) return false;
    const auto p=guest.map_anonymous(0,n+1,{true,true,false});
    std::uint64_t value=99,out=1;
    if (!check(p.address && p.error==E::none && guest.anonymous_bytes()==2*n &&
               guest.read(p.address,&out,sizeof out) && out==0 &&
               guest.write(p.address+n-4,&value,sizeof value) &&
               guest.call(code,{p.address+n-4}).value==99 &&
               guest.map_anonymous(p.address,n,{},true).error==E::exists &&
               guest.map_anonymous(p.address+1,n,{},true).error==E::invalid &&
               guest.map_anonymous(0,n,{true,true,true}).error==E::protection &&
               guest.unmap_anonymous(code,n)==E::invalid &&
               guest.protect_anonymous(stack,n,{})==E::invalid,"VM zero/page/guard/collision")) return false;
    if (!check(guest.protect_anonymous(p.address+n,n,{})==E::none &&
               !guest.write(p.address+n-4,&value,sizeof value) &&
               guest.call(code,{p.address+n}).status==CallStatus::memory_fault &&
               guest.protect_anonymous(p.address+n,n,{true,true,false})==E::none &&
               guest.call(code,{p.address+n-4}).value==99,"VM permissions and cross-page atomicity")) return false;
    const auto block=guest.map_anonymous(p.address+2*n,n,{},true);
    if (!check(block.address && guest.remap_anonymous(p.address,2*n,3*n,false).error==E::no_memory,
               "VM growth without MAYMOVE")) return false;
    const auto moved=guest.remap_anonymous(p.address,2*n,3*n,true);
    if (!check(moved.address && moved.address!=p.address && guest.anonymous_bytes()==4*n &&
               !guest.read(p.address,&out,sizeof out) &&
               guest.call(code,{moved.address+n-4}).value==99 &&
               guest.remap_anonymous(moved.address,3*n,n,false).address==moved.address &&
               guest.anonymous_bytes()==2*n && guest.unmap_anonymous(block.address,n)==E::none &&
               guest.unmap_anonymous(block.address,n)==E::none,"VM MAYMOVE/shrink/hole lifetime")) return false;

    std::array<std::uint8_t,8> stub{0x20,0x00,0x80,0xd2,0xc0,0x03,0x5f,0xd6}; // mov x0,#1; ret
    if (!check(guest.write(moved.address,stub.data(),stub.size()) &&
               guest.protect_anonymous(moved.address,n,{true,false,true})==E::none &&
               !guest.write(moved.address,stub.data(),stub.size()) &&
               !guest.install_guest_detour(code,moved.address) &&
               !guest.install_guest_detour(moved.address,code) &&
               guest.call(moved.address).value==1,"VM executable publication")) return false;
    stub[0]=0x40; // mov x0,#2
    if (!check(guest.bind_import(import,[&](GuestMachine& m) {
            return m.protect_anonymous(moved.address,n,{true,true,false})==E::none &&
                   m.write(moved.address,stub.data(),stub.size()) &&
                   m.protect_anonymous(moved.address,n,{true,false,true})==E::none &&
                   m.schedule_callback(moved.address,{},[](GuestMachine&){return true;});
        }) && guest.call(code+8,{0,import}).value==2,"VM W^X and translated code coherence in an import")) return false;
    if (!check(guest.unmap_anonymous(moved.address,n)==E::none &&
               guest.call(moved.address).status==CallStatus::invalid_entry && guest.anonymous_bytes()==0,
               "VM final cleanup and revoked execute")) return false;
    const auto reuse=guest.map_anonymous(moved.address,n,{true,true,false},true);
    return check(reuse.address==moved.address && guest.read(reuse.address,&out,sizeof out) && out==0 &&
                 guest.unmap_anonymous(reuse.address,n)==E::none &&
                 guest.map_anonymous(0,GuestMachine::vm_budget+n,{}).error==E::no_memory,
                 "VM zeroed reuse, accounting and resource cap");
}

bool detour_capacity(bool accelerated) {
    static_assert(GuestMachine::max_guest_detours >= 1024);
    GuestMachine guest(accelerated);
    constexpr auto max = GuestMachine::max_guest_detours;
    std::array<std::uint32_t, (max + 2) * 2> entries{};
    auto address = [](std::size_t i) { return code + i * 8; };
    for (std::size_t i = 0; i < max + 2; ++i) {
        entries[2*i] = 0xd2800000u | (static_cast<std::uint32_t>(i) << 5); // mov x0, #i
        entries[2*i+1] = 0xd65f03c0; // ret
    }
    if (!check(guest.map_region(code, sizeof(entries), {true,false,true},
                                reinterpret_cast<const std::uint8_t*>(entries.data()), sizeof(entries)) &&
               guest.map_region(stack,4096,{true,true,false}) && guest.configure_thread(stack+4096),
               "detour capacity test mappings")) return false;
    auto result = [&](GuestMachine::Address pc, std::size_t expected) {
        const auto run = guest.call(pc);
        return run.status == CallStatus::returned && run.value == expected;
    };
    if (!check(result(address(0),0) &&
               !guest.install_guest_detour(address(0)+1,address(1)) &&
               !guest.install_guest_detour(address(0),stack) &&
               !guest.install_guest_detour(address(0),address(0)),
               "detour capacity rejects invalid entries before allocating")) return false;

    std::array<GuestMachine::Address,max> old{};
    for (std::size_t i = 0; i < max; ++i) {
        auto token = guest.install_guest_detour(address(0),address(i+1));
        if (!check(token && (!i || *token > old[i-1]), "detour capacity allocates distinct tokens"))
            return false;
        old[i] = *token;
        if (i == 0 && !check(!guest.install_guest_detour(address(0),address(1)),
                              "detour capacity duplicate rejected without using slot")) return false;
    }
    const auto final_pristine = guest.pristine_guest_entry(old[max-1]);
    if (!check(final_pristine && *final_pristine > old[max-1] &&
               !guest.bind_import(*final_pristine, [](auto&){ return true; }) &&
               !guest.bind_import(old[max-1], [](auto&){ return true; }),
               "original and pristine tokens cannot be bound as imports")) return false;
    if (!check(result(address(0),max) && result(old[max-1],max-1) &&
               result(old[129],129) && result(*final_pristine,0),
               "long detour chain preserves previous and pristine entry semantics")) return false;
    if (!check(guest.set_guest_detour_enabled(old[max-2],false) &&
               result(old[max-1],max-2) &&
               guest.remove_guest_detour(old[max-1]) &&
               result(address(0),max-2) && result(old[max-1],max-2),
               "disabled entries skipped and deleted continuation retains behavior")) return false;
    return check(!guest.install_guest_detour(address(0),address(max+1)) &&
                 !guest.set_guest_detour_enabled(old[max-1],true),
                 "lifetime exhaustion does not recycle a deleted continuation token");
}
}

int main(int argc, char** argv) {
    const bool accelerated = argc == 2 && std::string_view(argv[1]) == "--rw-page-table";
    if (argc > 1 && !accelerated) return 2;
    if (!virtual_memory(accelerated) || !detour_capacity(accelerated)) return 1;
    GuestMachine guest(accelerated);
    const std::array<std::uint32_t, 37> words{
        0xaa1e03f3, // mov x19, x30
        0xd63f0020, // blr x1
        0xaa1303fe, // mov x30, x19
        0xd65f03c0, // ret
        0xd53bd040, // mrs x0, tpidr_el0
        0xd65f03c0, // ret
        0x14000000, // b .
        0xf9400000, // ldr x0, [x0]
        0xd65f03c0, // ret
        0x885f7c01, // ldxr w1, [x0]
        0x11000421, // add w1, w1, #1
        0x88027c01, // stxr w2, w1, [x0]
        0x2a0203e0, // mov w0, w2
        0xd65f03c0, // ret
        0xd65f03c0, // ret (separately addressable executable entry)
        0xaa1e03f3, // mov x19, x30
        0xaa0203f4, // mov x20, x2
        0xaa0103f5, // mov x21, x1
        0xd63f02a0, // loop: blr x21
        0x910012b5, // add x21, x21, #4
        0xd1000694, // sub x20, x20, #1
        0xb5ffffb4, // cbnz x20, loop
        0xaa1303fe, // mov x30, x19
        0xd65f03c0, // ret
        0xd503201f, // nop
        0xf9000001, // str x1, [x0]
        0xd65f03c0, // ret
        0x9e660000, // fmov x0,d0
        0xd65f03c0, // ret
        0x91000800, // add x0,x0,#2 (callback)
        0xd65f03c0, // ret to callback continuation gate
        0x3d800000, // str q0, [x0]
        0xd65f03c0, // ret
        0xa9bf7bfd, // stp x29,x30,[sp,#-16]!
        0xd63f0020, // blr x1
        0xa8c17bfd, // ldp x29,x30,[sp],#16
        0xd65f03c0, // ret
    };
    std::array<std::uint8_t, words.size() * 4> bytes{};
    for (std::size_t i = 0; i < words.size(); ++i)
        for (std::size_t j = 0; j < 4; ++j) bytes[i * 4 + j] = words[i] >> (j * 8);

    if (!check(guest.map_region(code, bytes.size(), {true, false, true}, bytes.data(), bytes.size()) &&
               guest.map_region(stack, 0x1000, {true, true, false}) &&
               guest.map_region(tls, 0x1000, {true, true, false}) &&
               guest.configure_thread(stack + 0x1000, tls), "initial mappings/SP/TLS")) return 1;
    if (!check(!guest.map_region(code + 4, 16, {true, false, true}) &&
               !guest.map_region(stack - 0x1000, 4096, {true, true, true}) &&
               !guest.map_region(import, 4, {true, false, true}) &&
               !guest.write(code, bytes.data(), 4), "overlap/W+X/gate rejection")) return 1;

    if (!check(guest.bind_import(import, [](GuestMachine& current) {
            return current.stack_pointer() == stack + 0x1000 &&
                   current.call(code).status == CallStatus::busy &&
                   current.write_float_bits(0, 0x3fc00000) &&
                   current.read_float_bits(0) == 0x3fc00000 &&
                   current.write_double_bits(1, 0x4008000000000000ull) &&
                   current.read_double_bits(1) == 0x4008000000000000ull &&
                   current.write_register(0, current.read_register(0) + 2);
        }), "bind host import")) return 1;

    const auto result = guest.call(code, {40, import});
    if (result.status != CallStatus::returned)
        std::fprintf(stderr, "import/return diagnostic: status=%d pc=%#llx fault=%#llx\n",
                     static_cast<int>(result.status), static_cast<unsigned long long>(result.pc),
                     static_cast<unsigned long long>(result.fault_address));
    if (!check(result.status == CallStatus::returned && result.value == 42 &&
               result.pc == GuestMachine::return_address, "import/resume/LR return")) return 1;
    const auto first_trace = guest.recent_imports();
    if (!check(first_trace.size() == 1 && first_trace[0].gate == import &&
               first_trace[0].caller_lr == code + 8, "import transition guest VAs")) return 1;
    const auto tls_result = guest.call(code + 16);
    if (!check(tls_result.status == CallStatus::returned && tls_result.value == tls, "guest TLS read")) return 1;
    if (!check(guest.recent_imports().empty(), "trace reset on next call")) return 1;
    if (!check(guest.call(code + 24, {}, 16).status == CallStatus::tick_limit, "endless branch budget")) return 1;
    const auto fault = guest.call(code + 28, {0xffff});
    if (!check(fault.status == CallStatus::memory_fault && fault.fault_address == 0xffff && fault.pc == code + 28,
               "unmapped guest data fault")) return 1;
    const auto gate_fault = guest.call(code, {40, import + 4});
    if (!check(gate_fault.status == CallStatus::memory_fault && gate_fault.fault_address == import + 4 && gate_fault.pc == import + 4,
               "unbound gate fetch fault")) return 1;
    if (!check(guest.call(stack).status == CallStatus::invalid_entry, "non-executable entry")) return 1;
    if (!check(guest.call(code, {8, import}).value == 10, "reuse after faults")) return 1;
    // Warm the original JIT block, then exercise redirection, one-instruction
    // original continuation, enable/disable, deletion and unchanged RX bytes.
    const auto detour_target=code+29*4;
    const auto calls_as=[&](std::uint64_t addr,std::uint64_t value,const char* phase) {
        const auto run=guest.call(addr,{40});
        if (run.status!=CallStatus::returned || run.value!=value)
            std::fprintf(stderr,"detour %s status=%d value=%llu pc=%#llx\n",phase,
                         static_cast<int>(run.status),static_cast<unsigned long long>(run.value),
                         static_cast<unsigned long long>(run.pc));
        return check(run.status==CallStatus::returned && run.value==value,phase);
    };
    if (!calls_as(detour_target,42,"warm entry")) return 1;
    const auto original=guest.install_guest_detour(detour_target,code+14*4);
    std::uint32_t instruction=0;
    if (!check(original && guest.read(detour_target,&instruction,4) && instruction==words[29],
               "install hook without changing code")) return 1;
    if (!calls_as(detour_target,40,"redirect entry") || !calls_as(*original,42,"call original")) return 1;
    const auto upper=guest.install_guest_detour(detour_target,code+3*4);
    const auto pristine=upper?guest.pristine_guest_entry(*upper):std::nullopt;
    if (!check(upper && pristine,"stack gameplay detours") ||
        !calls_as(*upper,40,"upper old function calls lower detour") ||
        !calls_as(*pristine,42,"pristine entry skips detour chain") ||
        !check(guest.remove_guest_detour(*upper),"remove upper detour")) return 1;
    if (!check(guest.set_guest_detour_enabled(*original,false),"disable") ||
        !calls_as(detour_target,42,"disabled entry")) return 1;
    if (!check(guest.set_guest_detour_enabled(*original,true),"enable") ||
        !calls_as(detour_target,40,"reenabled entry")) return 1;
    if (!check(guest.remove_guest_detour(*original),"delete") ||
        !calls_as(detour_target,42,"restored entry") || !calls_as(*original,42,"retained original") ||
        !check(!guest.set_guest_detour_enabled(*original,true),"deleted handle rejected")) return 1;
    const auto atomic = guest.call(code + 36, {atomic_data});
    std::array<std::uint8_t, 4> value{};
    if (!check(atomic.status == CallStatus::returned && atomic.value == 0 &&
               guest.read(atomic_data, value.data(), value.size()) &&
               value == std::array<std::uint8_t, 4>{1, 0, 0, 0}, "guest load/store exclusive")) return 1;
    const auto write_fault = guest.call(code + 96, {code, 0});
    if (!check(write_fault.status == CallStatus::memory_fault && write_fault.fault_address == code &&
               write_fault.pc == code + 100, "exact store fault PC after preceding instruction")) return 1;
    constexpr std::uint64_t arg_bits = 0x4008000000000000ull;
    const auto mixed = guest.call(code+108, {}, 32, {arg_bits});
    if (!check(mixed.status == CallStatus::returned && mixed.value == arg_bits,
               "mixed JNI call seeds AAPCS64 scalar argument lanes")) return 1;
    constexpr auto callback_gate = import + 0x300;
    if (!check(guest.bind_import(callback_gate, [](GuestMachine& m) {
        return m.schedule_callback(code+116, {40}, [](GuestMachine& done) {
            return done.write_register(0,done.read_register(0)+1);
        });
    }), "bind callback continuation import")) return 1;
    const auto callback = guest.call(code,{0,callback_gate});
    if (!check(callback.status == CallStatus::returned && callback.value == 43,
               "guest callback return resumes original caller")) return 1;
    constexpr auto trace_start = import + 0x400;
    for (unsigned i = 0; i < 28; ++i) {
        if (!check(guest.bind_import(trace_start + 4 * i, [i](GuestMachine&) { return i < 27; }),
                   "bind all rolling trace entries")) return 1;
    }
    const auto trace_fault = guest.call(code + 60, {0, trace_start, 28});
    const auto trace = guest.recent_imports();
    if (!check(trace_fault.status == CallStatus::import_failed && trace.size() == 24,
               "trace capacity and final failed import")) return 1;
    for (std::size_t i = 0; i < trace.size(); ++i) {
        if (!check(trace[i].gate == trace_start + 4 * (i + 4) && trace[i].caller_lr == code + 76,
                   "rolling trace dispatch order")) return 1;
    }
    // Warm both cache lanes and cross immediately adjacent regions. Failed
    // transactions must not modify either host output or the guest prefix.
    constexpr auto adjacent = 0x30000;
    const std::array<std::uint8_t, 8> chunk{1, 2, 3, 4, 5, 6, 7, 8};
    const std::array<std::uint8_t, 8> guard{255, 255, 255, 255, 255, 255, 255, 255};
    std::array<std::uint8_t, 8> cross{};
    if (!check(guest.map_region(adjacent, 4, {true, true, false}) &&
               guest.map_region(adjacent + 4, 4, {true, true, false}) &&
               guest.map_region(adjacent + 8, 4, {true, false, false}) &&
               guest.map_region(adjacent + 12, 4, {false, false, true}) &&
               guest.write(adjacent, chunk.data(), chunk.size()) &&
               guest.read(adjacent, cross.data(), cross.size()) && cross == chunk &&
               guest.can_write(adjacent, chunk.size()) &&
               !guest.can_write(adjacent + 4, chunk.size()) &&
               !guest.write(adjacent + 4, guard.data(), guard.size()) &&
               guest.read(adjacent, cross.data(), cross.size()) && cross == chunk,
               "cross-region read/write and readonly-prefix atomicity")) return 1;
    cross = guard;
    if (!check(!guest.read(adjacent + 8, cross.data(), cross.size()) && cross == guard &&
               !guest.read(UINT64_MAX - 3, cross.data(), cross.size()) && cross == guard,
               "cross-region read rejection preserves result; no unsigned overflow")) return 1;
    constexpr std::uint64_t low = 0x50000;
    constexpr std::uint64_t high = 0x100050000;
    constexpr std::uint64_t partial = 0x60010;
    constexpr std::uint64_t edge = 0xfffff000;
    if (!check(guest.map_region(low, 4096, {true, true, false}) &&
               guest.map_region(low + 4096, 4096, {true, false, false}) &&
               guest.map_region(high, 4096, {true, true, false}) &&
               guest.map_region(partial, 4096 - 32, {true, true, false}) &&
               guest.map_region(edge, 4096, {true, true, false}) &&
               guest.map_region(edge + 4096, 4096, {true, false, false}),
               "page-table page/edge/high mappings")) return 1;
    if (!check(guest.call(code + 96, {low, 0x11223344}).status == CallStatus::returned &&
               guest.call(code + 96, {high, 0x55667788}).status == CallStatus::returned &&
               guest.call(code + 28, {low}).value == 0x11223344 &&
               guest.call(code + 28, {high}).value == 0x55667788 &&
               guest.call(code + 28, {high + 0x100000000}).status == CallStatus::memory_fault,
               "mapped high addresses do not mirror low pages")) return 1;
    if (!check(guest.call(code + 96, {partial, 9}).status == CallStatus::returned &&
               guest.call(code + 28, {partial}).value == 9 &&
               guest.call(code + 96, {partial - 4, 9}).status == CallStatus::memory_fault &&
               guest.call(code + 96, {low + 4096, 9}).status == CallStatus::memory_fault,
               "partial-page holes and read-only pages remain checked")) return 1;
    for (auto boundary : {low + 4096, edge + 4096}) {
        const auto cross8 = guest.call(code + 96, {boundary - 4, UINT64_MAX});
        const auto cross16 = guest.call(code + 124, {boundary - 8}, 32, {UINT64_MAX});
        if (!check(cross8.status == CallStatus::memory_fault && cross8.pc == code + 100 &&
                   cross16.status == CallStatus::memory_fault && cross16.pc == code + 124 &&
                   guest.call(code + 28, {boundary - 8}).value == 0,
                   "unaligned 64-/128-bit cross-page store fault preserves writable prefix")) return 1;
        if (!check(guest.call(code + 28, {boundary - 4}).status == CallStatus::returned,
                   "cross-page load succeeds when both halves readable")) return 1;
    }
    if (!check(guest.recent_pc_profile().sites.empty() &&
               guest.set_profile_slice(1), "profile starts disabled and can be enabled")) return 1;
    const auto profiled_loop = guest.call(code + 24, {}, 700);
    const auto loop_profile = guest.recent_pc_profile();
    if (!check(profiled_loop.status == CallStatus::tick_limit && profiled_loop.pc == code + 24 &&
               loop_profile.total_samples == 700 && loop_profile.retained_samples == 512 &&
               loop_profile.sites.size() == 1 && loop_profile.sites[0].pc == code + 24 &&
               loop_profile.sites[0].count == 512,
               "profile respects overall tick budget and reports exact retained histogram")) return 1;
    if (!check(guest.set_profile_slice(16), "change profile slice")) return 1;
    const auto profiled_gates = guest.call(code + 60, {0, trace_start, 28});
    const auto gates_profile = guest.recent_pc_profile();
    if (!check(profiled_gates.status == CallStatus::import_failed &&
               guest.recent_imports().size() == 24 &&
               gates_profile.total_samples >= 2 &&
               gates_profile.retained_samples == gates_profile.total_samples &&
               !gates_profile.sites.empty(),
               "sliced executions preserve gate dispatch and aggregate across short gate stops")) return 1;
    for (const auto& site : gates_profile.sites)
        if (!check(site.pc >= code + 60 && site.pc < code + 96 && site.count != 0,
                   "samples are guest code addresses, not synthetic import gates")) return 1;
    if (!check(guest.set_profile_slice(1) &&
               guest.call(code, {40, import}).value == 42,
               "profiled call preserves registers and guest return")) return 1;
    if (!check(guest.set_profile_slice(0) &&
               guest.call(code + 24, {}, 16).status == CallStatus::tick_limit &&
               guest.recent_pc_profile().sites.empty(),
               "disable sampling and reset last call histogram")) return 1;
    constexpr std::uint64_t worker_stack=0x70000,worker_tls=0x71000,worker_errno=worker_tls+0x100;
    constexpr auto spawn_gate=import+0x304;
    constexpr auto wait_gate=import+0x308;
    bool destructor_started=false,destructor_completed=false;
    if (!check(guest.map_region(worker_stack,4096,{true,true,false}) &&
               guest.map_region(worker_tls,4096,{true,true,false}) &&
               guest.bind_import(spawn_gate,[&](GuestMachine& m) {
                   return m.current_thread()==1 && m.errno_address(tls)==tls &&
                          m.start_thread(2,code+16,0,worker_stack+4096,worker_tls,worker_errno,
                            [&](GuestMachine& worker) {
                                if (worker.current_thread()!=2 || worker.errno_address(tls)!=worker_errno)
                                    return false;
                                if (destructor_started) return destructor_completed;
                                destructor_started=true;
                                return worker.schedule_callback(code+116,{40},[&](GuestMachine& finishing) {
                                    destructor_completed=finishing.read_register(0)==42;
                                    return destructor_completed;
                                });
                            }) &&
                          m.schedule_callback(code+132,{55,wait_gate},[](GuestMachine& done) {
                              return done.write_register(0,done.read_register(0)+3);
                          });
               }) &&
               guest.bind_import(wait_gate,[](GuestMachine& m) {
                   if (m.current_thread()!=1 || m.read_register(0)!=55) return false;
                   const auto ret=m.thread_result(2);
                   return ret ? m.write_register(0,*ret) : m.retry_import_after_yield();
               }),"bind cooperative guest thread test")) return 1;
    const auto threaded=guest.call(code,{0,spawn_gate},100000);
    if (threaded.status!=CallStatus::returned || threaded.value!=worker_tls+3)
        std::fprintf(stderr,"thread test: status=%d value=%#llx pc=%#llx fault=%#llx, exit=%d/%d\n",
                     static_cast<int>(threaded.status),static_cast<unsigned long long>(threaded.value),
                     static_cast<unsigned long long>(threaded.pc),static_cast<unsigned long long>(threaded.fault_address),
                     destructor_started,destructor_completed);
    if (!check(threaded.status==CallStatus::returned && threaded.value==worker_tls+3 &&
               destructor_started && destructor_completed && guest.current_thread()==1 &&
               guest.errno_address(tls)==tls && guest.release_thread(2),
               "worker TLS, independent callback frames, retry argument/LR preservation, exit result")) return 1;
    std::printf("A64 guest machine (%s): mappings, host import/return, TLS, FP registers, budget, exclusives, fault PCs, bounded traces, and page boundaries passed\n", accelerated ? "RW pages on" : "RW pages off");
}
