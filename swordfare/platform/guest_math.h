#pragma once

#include <string_view>

namespace swordfare::cpu { class GuestMachine; }

namespace swordfare::platform {

bool has_guest_math_import(std::string_view name);
// Uses AAPCS64 scalar FP registers. False means an unknown import or invalid
// sincosf output memory; both outputs are checked before either write.
bool dispatch_guest_math(std::string_view name, cpu::GuestMachine& guest);

} // namespace swordfare::platform
