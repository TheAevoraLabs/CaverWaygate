// SPDX-License-Identifier: GPL-3.0-only
#include "jni_table.h"
#include "runtime.h"
#include "../cpu/guest_machine.h"

#include <array>
#include <limits>
#include <thread>

namespace swordfare::android {
namespace {
constexpr std::size_t page_size = 4096;
constexpr Word word_size = 8;
constexpr Word gate_size = 4;

// JNI 1.6 guest indices, in publication order. Slot names are ABI metadata;
// no host jni.h structures, process symbols or function addresses are mapped.
constexpr std::array<std::string_view, jni_environment_slots> env_names{{
    "", // 0
    "", // 1
    "", // 2
    "", // 3
    "GetVersion", // 4
    "DefineClass", // 5
    "FindClass", // 6
    "FromReflectedMethod", // 7
    "FromReflectedField", // 8
    "ToReflectedMethod", // 9
    "GetSuperclass", // 10
    "IsAssignableFrom", // 11
    "ToReflectedField", // 12
    "Throw", // 13
    "ThrowNew", // 14
    "ExceptionOccurred", // 15
    "ExceptionDescribe", // 16
    "ExceptionClear", // 17
    "FatalError", // 18
    "PushLocalFrame", // 19
    "PopLocalFrame", // 20
    "NewGlobalRef", // 21
    "DeleteGlobalRef", // 22
    "DeleteLocalRef", // 23
    "IsSameObject", // 24
    "NewLocalRef", // 25
    "EnsureLocalCapacity", // 26
    "AllocObject", // 27
    "NewObject", // 28
    "NewObjectV", // 29
    "NewObjectA", // 30
    "GetObjectClass", // 31
    "IsInstanceOf", // 32
    "GetMethodID", // 33
    "CallObjectMethod", // 34
    "CallObjectMethodV", // 35
    "CallObjectMethodA", // 36
    "CallBooleanMethod", // 37
    "CallBooleanMethodV", // 38
    "CallBooleanMethodA", // 39
    "CallByteMethod", // 40
    "CallByteMethodV", // 41
    "CallByteMethodA", // 42
    "CallCharMethod", // 43
    "CallCharMethodV", // 44
    "CallCharMethodA", // 45
    "CallShortMethod", // 46
    "CallShortMethodV", // 47
    "CallShortMethodA", // 48
    "CallIntMethod", // 49
    "CallIntMethodV", // 50
    "CallIntMethodA", // 51
    "CallLongMethod", // 52
    "CallLongMethodV", // 53
    "CallLongMethodA", // 54
    "CallFloatMethod", // 55
    "CallFloatMethodV", // 56
    "CallFloatMethodA", // 57
    "CallDoubleMethod", // 58
    "CallDoubleMethodV", // 59
    "CallDoubleMethodA", // 60
    "CallVoidMethod", // 61
    "CallVoidMethodV", // 62
    "CallVoidMethodA", // 63
    "CallNonvirtualObjectMethod", // 64
    "CallNonvirtualObjectMethodV", // 65
    "CallNonvirtualObjectMethodA", // 66
    "CallNonvirtualBooleanMethod", // 67
    "CallNonvirtualBooleanMethodV", // 68
    "CallNonvirtualBooleanMethodA", // 69
    "CallNonvirtualByteMethod", // 70
    "CallNonvirtualByteMethodV", // 71
    "CallNonvirtualByteMethodA", // 72
    "CallNonvirtualCharMethod", // 73
    "CallNonvirtualCharMethodV", // 74
    "CallNonvirtualCharMethodA", // 75
    "CallNonvirtualShortMethod", // 76
    "CallNonvirtualShortMethodV", // 77
    "CallNonvirtualShortMethodA", // 78
    "CallNonvirtualIntMethod", // 79
    "CallNonvirtualIntMethodV", // 80
    "CallNonvirtualIntMethodA", // 81
    "CallNonvirtualLongMethod", // 82
    "CallNonvirtualLongMethodV", // 83
    "CallNonvirtualLongMethodA", // 84
    "CallNonvirtualFloatMethod", // 85
    "CallNonvirtualFloatMethodV", // 86
    "CallNonvirtualFloatMethodA", // 87
    "CallNonvirtualDoubleMethod", // 88
    "CallNonvirtualDoubleMethodV", // 89
    "CallNonvirtualDoubleMethodA", // 90
    "CallNonvirtualVoidMethod", // 91
    "CallNonvirtualVoidMethodV", // 92
    "CallNonvirtualVoidMethodA", // 93
    "GetFieldID", // 94
    "GetObjectField", // 95
    "GetBooleanField", // 96
    "GetByteField", // 97
    "GetCharField", // 98
    "GetShortField", // 99
    "GetIntField", // 100
    "GetLongField", // 101
    "GetFloatField", // 102
    "GetDoubleField", // 103
    "SetObjectField", // 104
    "SetBooleanField", // 105
    "SetByteField", // 106
    "SetCharField", // 107
    "SetShortField", // 108
    "SetIntField", // 109
    "SetLongField", // 110
    "SetFloatField", // 111
    "SetDoubleField", // 112
    "GetStaticMethodID", // 113
    "CallStaticObjectMethod", // 114
    "CallStaticObjectMethodV", // 115
    "CallStaticObjectMethodA", // 116
    "CallStaticBooleanMethod", // 117
    "CallStaticBooleanMethodV", // 118
    "CallStaticBooleanMethodA", // 119
    "CallStaticByteMethod", // 120
    "CallStaticByteMethodV", // 121
    "CallStaticByteMethodA", // 122
    "CallStaticCharMethod", // 123
    "CallStaticCharMethodV", // 124
    "CallStaticCharMethodA", // 125
    "CallStaticShortMethod", // 126
    "CallStaticShortMethodV", // 127
    "CallStaticShortMethodA", // 128
    "CallStaticIntMethod", // 129
    "CallStaticIntMethodV", // 130
    "CallStaticIntMethodA", // 131
    "CallStaticLongMethod", // 132
    "CallStaticLongMethodV", // 133
    "CallStaticLongMethodA", // 134
    "CallStaticFloatMethod", // 135
    "CallStaticFloatMethodV", // 136
    "CallStaticFloatMethodA", // 137
    "CallStaticDoubleMethod", // 138
    "CallStaticDoubleMethodV", // 139
    "CallStaticDoubleMethodA", // 140
    "CallStaticVoidMethod", // 141
    "CallStaticVoidMethodV", // 142
    "CallStaticVoidMethodA", // 143
    "GetStaticFieldID", // 144
    "GetStaticObjectField", // 145
    "GetStaticBooleanField", // 146
    "GetStaticByteField", // 147
    "GetStaticCharField", // 148
    "GetStaticShortField", // 149
    "GetStaticIntField", // 150
    "GetStaticLongField", // 151
    "GetStaticFloatField", // 152
    "GetStaticDoubleField", // 153
    "SetStaticObjectField", // 154
    "SetStaticBooleanField", // 155
    "SetStaticByteField", // 156
    "SetStaticCharField", // 157
    "SetStaticShortField", // 158
    "SetStaticIntField", // 159
    "SetStaticLongField", // 160
    "SetStaticFloatField", // 161
    "SetStaticDoubleField", // 162
    "NewString", // 163
    "GetStringLength", // 164
    "GetStringChars", // 165
    "ReleaseStringChars", // 166
    "NewStringUTF", // 167
    "GetStringUTFLength", // 168
    "GetStringUTFChars", // 169
    "ReleaseStringUTFChars", // 170
    "GetArrayLength", // 171
    "NewObjectArray", // 172
    "GetObjectArrayElement", // 173
    "SetObjectArrayElement", // 174
    "NewBooleanArray", // 175
    "NewByteArray", // 176
    "NewCharArray", // 177
    "NewShortArray", // 178
    "NewIntArray", // 179
    "NewLongArray", // 180
    "NewFloatArray", // 181
    "NewDoubleArray", // 182
    "GetBooleanArrayElements", // 183
    "GetByteArrayElements", // 184
    "GetCharArrayElements", // 185
    "GetShortArrayElements", // 186
    "GetIntArrayElements", // 187
    "GetLongArrayElements", // 188
    "GetFloatArrayElements", // 189
    "GetDoubleArrayElements", // 190
    "ReleaseBooleanArrayElements", // 191
    "ReleaseByteArrayElements", // 192
    "ReleaseCharArrayElements", // 193
    "ReleaseShortArrayElements", // 194
    "ReleaseIntArrayElements", // 195
    "ReleaseLongArrayElements", // 196
    "ReleaseFloatArrayElements", // 197
    "ReleaseDoubleArrayElements", // 198
    "GetBooleanArrayRegion", // 199
    "GetByteArrayRegion", // 200
    "GetCharArrayRegion", // 201
    "GetShortArrayRegion", // 202
    "GetIntArrayRegion", // 203
    "GetLongArrayRegion", // 204
    "GetFloatArrayRegion", // 205
    "GetDoubleArrayRegion", // 206
    "SetBooleanArrayRegion", // 207
    "SetByteArrayRegion", // 208
    "SetCharArrayRegion", // 209
    "SetShortArrayRegion", // 210
    "SetIntArrayRegion", // 211
    "SetLongArrayRegion", // 212
    "SetFloatArrayRegion", // 213
    "SetDoubleArrayRegion", // 214
    "RegisterNatives", // 215
    "UnregisterNatives", // 216
    "MonitorEnter", // 217
    "MonitorExit", // 218
    "GetJavaVM", // 219
    "GetStringRegion", // 220
    "GetStringUTFRegion", // 221
    "GetPrimitiveArrayCritical", // 222
    "ReleasePrimitiveArrayCritical", // 223
    "GetStringCritical", // 224
    "ReleaseStringCritical", // 225
    "NewWeakGlobalRef", // 226
    "DeleteWeakGlobalRef", // 227
    "ExceptionCheck", // 228
    "NewDirectByteBuffer", // 229
    "GetDirectBufferAddress", // 230
    "GetDirectBufferCapacity", // 231
    "GetObjectRefType", // 232
}};
constexpr std::array<std::string_view, jni_vm_slots> vm_names{{
    "", "", "", "DestroyJavaVM", "AttachCurrentThread", "DetachCurrentThread",
    "GetEnv", "AttachCurrentThreadAsDaemon",
}};

bool scalar_call_slot(unsigned index, unsigned base) noexcept {
    // Object/Z/B/C/S/I/J and void. F and D return in the SIMD register file
    // and are expressly unsupported by the Runtime word-only adapter.
    const unsigned return_family = (index - base) / 3;
    return return_family < 7 || return_family == 9;
}

bool env_supported(unsigned index) noexcept {
    if (index >= 34 && index <= 63) return scalar_call_slot(index,34);
    if (index >= 114 && index <= 143) return scalar_call_slot(index,114);
    switch (index) {
    case 4: case 6: case 17: case 21: case 22: case 23: case 24: case 25:
    case 31: case 33: case 113: case 144: case 145: case 150: case 167: case 168: case 169: case 170:
    case 171: case 176: case 200: case 208: case 219: case 228:
        return true;
    default: return false;
    }
}

struct Region { Word start, size; };
bool overlaps(Region a, Region b) noexcept {
    return a.start < b.start+b.size && b.start < a.start+a.size;
}

std::string entry_name(JniTableKind kind, unsigned index, std::string_view name) {
    return std::string(kind == JniTableKind::VirtualMachine ? "JavaVM[" : "JNIEnv[") +
        std::to_string(index) + "] " + std::string(name);
}
} // namespace

JniEntry describe_jni_entry(JniTableKind kind, unsigned index) noexcept {
    const bool vm = kind == JniTableKind::VirtualMachine;
    const auto size = vm ? vm_names.size() : env_names.size();
    if (index >= size) return {{}, JniCapability::Unsupported};
    const auto name = vm ? vm_names[index] : env_names[index];
    return {name, name.empty() ? JniCapability::Reserved :
        (vm ? index == 6 : env_supported(index)) ? JniCapability::Supported :
        JniCapability::Unsupported};
}

bool publish_jni_tables(cpu::GuestMachine& guest, Runtime& runtime,
                        JniTableLayout l, std::string& diagnostic) {
    diagnostic.clear();
    auto fail = [&](std::string error) {
        diagnostic = std::move(error);
        return false;
    };
    if (!l.env || l.env % page_size || l.env > std::numeric_limits<Word>::max()-page_size)
        return fail("invalid JNI page base");
    const std::array<Region,4> regions{{{l.env,word_size}, {l.vm,word_size},
        {l.env_table,word_size*env_names.size()}, {l.vm_table,word_size*vm_names.size()}}};
    for (unsigned j=0;j<regions.size();++j) {
        const auto region = regions[j];
        if (region.start % word_size || region.start < l.env ||
            region.start > l.env+page_size-region.size)
            return fail("JNI table record outside page or misaligned");
        for (unsigned i=0;i<j;++i)
            if (overlaps(regions[i],region))
                return fail("overlapping JNI table records");
    }
    const Region env_gates{l.env_gates, gate_size*env_names.size()};
    const Region vm_gates{l.vm_gates, gate_size*vm_names.size()};
    auto valid_gates = [](Region gates) {
        return gates.start % gate_size == 0 && gates.start >= cpu::GuestMachine::import_begin &&
            gates.start <= cpu::GuestMachine::import_end-gates.size;
    };
    if (!valid_gates(env_gates) || !valid_gates(vm_gates) || overlaps(env_gates,vm_gates))
        return fail("invalid or overlapping JNI import gate ranges");

    std::array<std::uint8_t,page_size> image{};
    auto word = [&](Word address, Word value) {
        auto offset = static_cast<std::size_t>(address-l.env);
        for (unsigned i=0;i<word_size;++i)
            image[offset+i] = static_cast<std::uint8_t>(value>>(i*8));
    };
    word(l.env,l.env_table);
    word(l.vm,l.vm_table);
    const auto thread = std::this_thread::get_id();
    auto publish = [&](JniTableKind kind, Word table, Word gates, Word receiver, unsigned size) {
        for (unsigned index=0;index<size;++index) {
            const auto entry = describe_jni_entry(kind,index);
            if (entry.capability == JniCapability::Reserved) continue;
            const Word pc = gates+gate_size*index;
            word(table+word_size*index,pc);
            if (!guest.bind_import(pc,[&runtime,&diagnostic,thread,kind,index,entry,receiver](auto& cpu) {
                auto reject = [&](std::string_view reason) {
                    diagnostic = entry_name(kind,index,entry.name) + ": " + std::string(reason);
                    return false;
                };
                if (std::this_thread::get_id() != thread)
                    return reject("call from outside the owning emulation thread");
                if (cpu.read_register(0) != receiver)
                    return reject("wrong guest receiver");
                if (entry.capability != JniCapability::Supported)
                    return reject("unavailable in this runtime");
                Arguments args{};
                for (unsigned lane=0;lane<args.size();++lane) args[lane]=cpu.read_register(lane);
                const auto result = kind == JniTableKind::VirtualMachine ?
                    runtime.vm(index,args) : runtime.jni(index,args);
                // An engaged zero (null/void/false) or negative JNI-defined
                // error is an actual result, not a bridge dispatch failure.
                if (!result) return reject(runtime.diagnostic());
                return cpu.write_register(0,*result);
            }))
                return fail("could not bind " + entry_name(kind,index,entry.name));
        }
        return true;
    };
    if (!publish(JniTableKind::Environment,l.env_table,l.env_gates,l.env,env_names.size()) ||
        !publish(JniTableKind::VirtualMachine,l.vm_table,l.vm_gates,l.vm,vm_names.size()))
        return false;
    if (!guest.map_region(l.env,image.size(),{true,false,false},image.data(),image.size()))
        return fail("could not map immutable JNI tables");
    return true;
}
} // namespace swordfare::android
