// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace swordfare::cpu { class GuestMachine; }

namespace swordfare::android {
class Runtime;

enum class JniTableKind { Environment, VirtualMachine };
enum class JniCapability { Reserved, Unsupported, Supported };
struct JniEntry {
    std::string_view name;
    JniCapability capability;
};
struct JniTableLayout {
    std::uint64_t env, vm, env_table, vm_table, env_gates, vm_gates;
};

inline constexpr std::size_t jni_environment_slots = 233;
inline constexpr std::size_t jni_vm_slots = 8;
JniEntry describe_jni_entry(JniTableKind, unsigned index) noexcept;

// Bootstrap once on the emulation thread, before any guest entry point.
// Runtime and diagnostic must remain alive while guest calls can hit these gates.
// The four guest records must fit the same 4 KiB page beginning at layout.env.
// Failure is fatal to bootstrap: discard the GuestMachine, do not retry on it.
bool publish_jni_tables(cpu::GuestMachine& guest, Runtime& runtime,
                        JniTableLayout layout, std::string& diagnostic);
} // namespace swordfare::android
