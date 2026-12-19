#pragma once

#include <cstdint>
#include <string_view>

namespace swordfare::cpu { class GuestMachine; }

namespace swordfare::platform {

bool has_guest_numeric_import(std::string_view name);

// Android AArch64 LP64 numeric conversions, fixed to the C locale. x0 is
// a guest string, x1 an optional writable 8-byte guest endptr, and w2 is
// the base for integer conversions. The numeric result uses x0/s0/d0.
// The guest errno cell is 4 writable bytes; it is updated on range or
// invalid-base errors, and is unchanged on successful conversions.
bool dispatch_guest_numeric(std::string_view name, cpu::GuestMachine& guest,
                            std::uint64_t guest_errno_address);

} // namespace swordfare::platform
