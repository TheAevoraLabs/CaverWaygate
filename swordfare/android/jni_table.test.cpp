// SPDX-License-Identifier: GPL-3.0-only
#include "jni_table.h"
#include "runtime.h"
#include "../cpu/guest_machine.h"

#include <array>
#include <cstdlib>
#include <iostream>

using namespace swordfare::android;
using swordfare::cpu::GuestMachine;
using swordfare::cpu::CallStatus;

namespace {
void check(bool result, const char* description) {
    if (!result) { std::cerr << description << '\n'; std::exit(1); }
}

constexpr Word env=0x100000, vm=env+8, heap=0x101000, code=0x200000;
constexpr JniTableLayout layout{env,vm,env+0x20,env+0x800,
    GuestMachine::import_begin+0x4000,GuestMachine::import_begin+0x5000};

Word word(GuestMachine& guest, Word address) {
    std::array<std::uint8_t,8> bytes{};
    check(guest.read(address,bytes.data(),bytes.size()),"read guest word");
    Word value=0;
    for (unsigned i=0;i<bytes.size();++i) value|=Word(bytes[i])<<(8*i);
    return value;
}
}

int main(int argc, char** argv) {
    check(argc==2,"provide an existing disposable asset root");
    GuestMachine guest;
    check(guest.map_region(heap,4096,{true,true,false}),"map scratch");
    check(guest.configure_thread(heap+4096),"configure guest stack");
    GuestMemory gmem{
        [&](auto a,auto p,auto n) { return guest.read(a,p,n); },
        [&](auto a,auto p,auto n) { return guest.write(a,p,n); },
    };
    Runtime runtime(gmem,{env,vm,heap,2048},argv[1]);
    std::string diagnostic;
    auto bad=layout;
    bad.vm_table=bad.env_table;
    check(!publish_jni_tables(guest,runtime,bad,diagnostic) &&
        diagnostic.find("overlapping")!=std::string::npos,"reject overlapping records");
    bad=layout;
    bad.vm_gates=bad.env_gates+4;
    check(!publish_jni_tables(guest,runtime,bad,diagnostic) &&
        diagnostic.find("overlapping")!=std::string::npos,"reject overlapping gates");

    check(publish_jni_tables(guest,runtime,layout,diagnostic),"publish JNI table");
    check(word(guest,env)==layout.env_table && word(guest,vm)==layout.vm_table,"receiver indirection");
    check(word(guest,layout.env_table+3*8)==0 && word(guest,layout.vm_table+2*8)==0,"reserved slots");
    check(word(guest,layout.env_table+232*8)==layout.env_gates+232*4,"final JNI 1.6 slot");
    const std::array<std::uint8_t,8> zero{};
    check(!guest.write(layout.env_table,zero.data(),zero.size()),"table is immutable");
    check(!guest.write(vm,zero.data(),zero.size()),"receiver is immutable");

    // Each executable record is: ldr x9,[x7]; ldr x9,[x9,#slot*8]; br x9.
    // x7 supplies the table source separately so a forged x0 is testable.
    constexpr std::array<unsigned,6> slots{4,6,219,228,55,7};
    std::array<std::uint8_t,slots.size()*12> bytes{};
    std::size_t offset=0;
    for (auto slot:slots) {
        for (auto insn:{0xf94000e9u,0xf9400129u|(slot<<10),0xd61f0120u}) {
            for (unsigned i=0;i<4;++i) bytes[offset++]=static_cast<std::uint8_t>(insn>>(i*8));
        }
    }
    check(guest.map_region(code,bytes.size(),{true,false,true},bytes.data(),bytes.size()),"map AArch64 caller");
    auto call=[&](unsigned i,Word table_ref,Word receiver,Word out=0,Word version=0) {
        diagnostic.clear();
        return guest.call(code+i*12,{receiver,out,version,0,0,0,0,table_ref});
    };
    auto result=call(0,env,env);
    check(result.status==CallStatus::returned && result.value==0x00010006,"real JNI GetVersion gate");
    result=call(1,vm,vm,heap+3000,0x00010006);
    check(result.status==CallStatus::returned && result.value==0 && word(guest,heap+3000)==env,"real VM GetEnv gate");
    result=call(1,vm,vm,heap+3000,0x00010008);
    check(result.status==CallStatus::returned && static_cast<std::uint32_t>(result.value)==0xfffffffdu,"JNI_EVERSION is not a dispatch failure");
    result=call(2,env,env,heap+3010);
    check(result.status==CallStatus::returned && result.value==0 && word(guest,heap+3010)==vm,"real JNI GetJavaVM gate");
    result=call(3,env,env);
    check(result.status==CallStatus::returned && result.value==0,"ExceptionCheck returns supported zero");
    result=call(0,env,vm);
    check(result.status==CallStatus::import_failed && diagnostic.find("wrong guest receiver")!=std::string::npos,"wrong receiver traps");
    result=call(4,env,env);
    check(result.status==CallStatus::import_failed && diagnostic.find("CallFloatMethod")!=std::string::npos,"FP return traps with slot name");
    result=call(5,vm,vm);
    check(result.status==CallStatus::import_failed && diagnostic.find("AttachCurrentThreadAsDaemon")!=std::string::npos,"unsupported VM slot traps by name");
    result=call(1,env,env,0xfffffffffffffff0ull);
    check(result.status==CallStatus::import_failed && diagnostic.find("bad FindClass string")!=std::string::npos,"invalid guest pointer propagates runtime diagnostic");
    std::cout << "Swordfare JNI publication and AArch64 dispatch passed\n";
}
