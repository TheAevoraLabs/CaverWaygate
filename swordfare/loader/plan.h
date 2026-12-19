// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace swordfare::loader {

struct Region {
    std::uint64_t address;
    std::uint64_t flags;
    std::vector<std::uint8_t> bytes;
};

struct Import {
    std::uint64_t slot;
    std::int64_t addend;
    std::uint32_t kind;
    std::uint8_t type;
    bool weak;
    std::string name;
};

struct PlanExport {
    std::string name;
    std::uint64_t address, size;
    std::uint8_t type;
};

struct Plan {
    std::uint64_t base = 0;
    std::vector<Region> regions;
    std::vector<Import> imports;
    std::vector<std::uint64_t> initializers;
    std::string basename, soname;
    std::vector<std::string> needed;
    std::vector<PlanExport> exports;
    std::string stock_sha256, stock_build_id;
    std::uint64_t stock_file_size=0;
    bool experimental=false;
};

using ResolveImport = std::function<std::optional<std::uint64_t>(const Import&)>;

Plan read_plan(std::istream& stream);

// All required imports must resolve before changing any relocation slot.
// Strict boot is the default even for weak imports; callers can explicitly
// return zero for a weak import when its absence matches the guest ABI.
std::vector<std::string> relocate_imports(Plan& plan, const ResolveImport& resolve);

} // namespace swordfare::loader
