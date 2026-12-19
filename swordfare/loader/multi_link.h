// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "plan.h"

#include <cstddef>
#include <string_view>

namespace swordfare::loader {

struct ModuleExport {
    std::string name;
    std::uint64_t address;
    std::uint64_t size;
    std::uint8_t type;
};

struct LinkModule {
    std::string basename;
    std::string soname;
    std::vector<std::string> needed;
    Plan* plan;
    std::vector<ModuleExport> exports;
};

using IsSystemLibrary = std::function<bool(std::string_view)>;

// Link at most eight staged guest ELFs. Dependencies and symbol scopes are
// guest-only. Resolver addresses must refer to allowlisted guest ABI traps
// or guest ABI objects, never host code/data pointers. Plans are patched only
// after the whole group validates and resolves. Callback side effects are
// outside that transaction. Return module indices in dependency-first order.
// Unresolved weak symbols remain errors unless the ABI resolver explicitly
// approves a zero binding. Validation failures throw std::runtime_error.
std::vector<std::size_t> link_modules(const std::vector<LinkModule>&,
                                       const IsSystemLibrary&,
                                       const ResolveImport&,
                                       bool list_unresolved=false);

} // namespace swordfare::loader
