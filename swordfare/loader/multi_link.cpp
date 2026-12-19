// SPDX-License-Identifier: GPL-3.0-only
#include "multi_link.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace swordfare::loader {
namespace {

using Word = std::uint64_t;
constexpr auto max_word = std::numeric_limits<Word>::max();
constexpr Word max_image = 64ull << 20;
constexpr unsigned pf_x = 1, pf_w = 2, pf_r = 4;
constexpr unsigned stt_notype = 0, stt_object = 1, stt_func = 2;
constexpr unsigned jump_slot = 1026;

[[noreturn]] void error(const LinkModule& mod, const std::string& message) {
    throw std::runtime_error("Swordfare link " + mod.basename + ": " + message);
}

bool plain_name(std::string_view name) {
    return !name.empty() && name.size() <= 1024 &&
           name.find('\0') == std::string_view::npos &&
           name.find_first_of("\n\r\t") == std::string_view::npos;
}

bool identity(std::string_view name) {
    return plain_name(name) && name != "." && name != ".." &&
           name.find_first_of("/\\:") == std::string_view::npos;
}

bool contains(const Region& r, Word address, Word size) {
    return address >= r.address && size <= r.bytes.size() &&
           address - r.address <= r.bytes.size() - size;
}

std::optional<Word> adjusted(Word a, std::int64_t addend) {
    if (addend >= 0) {
        const auto amount = static_cast<Word>(addend);
        if (a > max_word - amount) return std::nullopt;
        return a + amount;
    }
    const auto amount = static_cast<Word>(-(addend + 1)) + 1;
    if (a < amount) return std::nullopt;
    return a - amount;
}

struct Symbol {
    const ModuleExport* value;
    const Region* region;
};

struct ModuleInfo {
    std::map<std::string_view, Symbol> exports;
    std::vector<std::size_t> deps;
    std::set<std::size_t> reachable;
    bool system = false;
    unsigned mark = 0;
};

struct Write {
    std::uint8_t* address;
    Word value;
};

} // namespace

std::vector<std::size_t> link_modules(const std::vector<LinkModule>& modules,
                                      const IsSystemLibrary& is_system,
                                      const ResolveImport& platform,bool list_unresolved) {
    const auto n = modules.size();
    if (n > 8) throw std::runtime_error("Swordfare link: too many guest modules");
    std::vector<ModuleInfo> info(n);
    std::map<std::string_view, std::size_t> identities;
    std::set<const Plan*> seen_plans;
    struct Interval { Word start, end; std::size_t mod; };
    std::vector<Interval> ranges;
    auto system_library = [&](std::string_view name) { return is_system && is_system(name); };

    for (std::size_t i = 0; i < n; ++i) {
        const auto& mod = modules[i];
        auto add_identity = [&](std::string_view name) {
            if (!identity(name) || system_library(name)) error(mod, "invalid or reserved module identity");
            const auto inserted = identities.emplace(name, i);
            if (!inserted.second && inserted.first->second != i)
                error(mod, "duplicate module identity: " + std::string(name));
        };
        add_identity(mod.basename);
        if (!mod.soname.empty()) add_identity(mod.soname);
        if (!mod.plan || !seen_plans.insert(mod.plan).second) error(mod, "missing or reused staged plan");
        const auto& plan = *mod.plan;
        if (plan.base == 0 || plan.base > max_word - max_image ||
            plan.regions.empty() || plan.regions.size() > 128 ||
            plan.imports.size() > 50000 || plan.initializers.size() > 4096 ||
            mod.exports.size() > 50000 || mod.needed.size() > 128)
            error(mod, "invalid staged plan size or base");
        for (const auto& r : plan.regions) {
            const Word size = r.bytes.size();
            if (!size || size > max_image || r.address < plan.base ||
                r.address - plan.base > max_image - size || r.flags > 7 ||
                ((r.flags & pf_w) && (r.flags & pf_x)))
                error(mod, "invalid staged guest memory range");
            ranges.push_back({r.address, r.address + size, i});
        }
        for (const auto entry : plan.initializers) {
            if (entry % 4 || std::none_of(plan.regions.begin(), plan.regions.end(), [&](const Region& r) {
                    return (r.flags & pf_x) && contains(r, entry, 4);
                })) error(mod, "initializer outside executable guest memory");
        }
        for (const auto& exp : mod.exports) {
            if (!plain_name(exp.name) || (exp.type != stt_func && exp.type != stt_object))
                error(mod, "invalid export: " + exp.name);
            const Word size = std::max<Word>(exp.size, exp.type == stt_func ? 4 : 1);
            const auto r = std::find_if(plan.regions.begin(), plan.regions.end(), [&](const Region& seg) {
                const bool executable = (seg.flags & pf_x) != 0;
                return (exp.type == stt_func ? (executable && exp.address % 4 == 0) :
                                               (seg.flags & pf_r)) &&
                       contains(seg, exp.address, size);
            });
            if (r == plan.regions.end()) error(mod, "export outside matching guest memory: " + exp.name);
            if (!info[i].exports.emplace(exp.name, Symbol{&exp, &*r}).second)
                error(mod, "ambiguous export: " + exp.name);
        }
    }

    std::sort(ranges.begin(), ranges.end(), [](const Interval& a, const Interval& b) { return a.start < b.start; });
    for (std::size_t i = 1; i < ranges.size(); ++i)
        if (ranges[i].start < ranges[i-1].end) error(modules[ranges[i].mod], "overlapping guest memory");

    for (std::size_t i = 0; i < n; ++i) {
        std::set<std::size_t> dependencies;
        for (const auto& name : modules[i].needed) {
            if (!identity(name)) error(modules[i], "invalid dependency identity");
            if (system_library(name)) {
                info[i].system = true;
            } else if (const auto found = identities.find(name); found != identities.end()) {
                if (dependencies.insert(found->second).second) info[i].deps.push_back(found->second);
            } else error(modules[i], "missing DT_NEEDED: " + name);
        }
    }

    std::vector<std::size_t> order;
    std::function<void(std::size_t)> visit = [&](std::size_t i) {
        auto& m = info[i];
        if (m.mark == 1) error(modules[i], "dependency cycle");
        if (m.mark == 2) return;
        m.mark = 1;
        for (const auto d : m.deps) {
            visit(d);
            m.reachable.insert(d);
            m.reachable.insert(info[d].reachable.begin(), info[d].reachable.end());
            m.system = m.system || info[d].system;
        }
        m.mark = 2;
        order.push_back(i);
    };
    for (std::size_t i = 0; i < n; ++i) visit(i);

    std::vector<Write> writes;
    for (const auto i : order) {
        const auto& mod = modules[i];
        auto& plan = *mod.plan;
        std::set<std::string_view> missing;
        std::map<std::string_view, std::optional<Symbol>> scope;
        for (const auto d : info[i].reachable) {
            for (const auto& pair : info[d].exports) {
                const auto inserted = scope.emplace(pair.first, pair.second);
                if (!inserted.second) inserted.first->second.reset();
            }
        }
        std::set<Word> slots;
        for (const auto& imp : plan.imports) {
            if ((imp.kind != 257 && imp.kind != 1025 && imp.kind != jump_slot) ||
                !plain_name(imp.name) || !slots.insert(imp.slot).second)
                error(mod, "invalid relocation: " + imp.name);
            if (const auto next = slots.upper_bound(imp.slot);
                (next != slots.end() && *next - imp.slot < 8) ||
                (slots.lower_bound(imp.slot) != slots.begin() &&
                    imp.slot - *std::prev(slots.lower_bound(imp.slot)) < 8))
                error(mod, "overlapping relocation slots");
            const auto region = std::find_if(plan.regions.begin(), plan.regions.end(), [&](const Region& r) {
                return (r.flags & pf_w) && contains(r, imp.slot, 8);
            });
            if (region == plan.regions.end()) error(mod, "relocation outside writable guest memory: " + imp.name);
            const auto expected = imp.type == stt_notype && imp.kind == jump_slot ? stt_func : imp.type;
            if ((expected != stt_func && expected != stt_object) ||
                (imp.kind == jump_slot && expected != stt_func))
                error(mod, "unsafe or unsupported import symbol type: " + imp.name);

            const auto symbol = scope.find(imp.name);
            std::optional<Word> result;
            if (symbol != scope.end()) {
                if (!symbol->second) error(mod, "ambiguous dependency export: " + imp.name);
                const auto& match = *symbol->second;
                if (match.value->type != expected) error(mod, "ABI import/export type mismatch: " + imp.name);
                result = adjusted(match.value->address, imp.addend);
                if (!result || (*result % 4 && expected == stt_func) ||
                    !contains(*match.region, *result, expected == stt_func ? 4 : 1))
                    error(mod, "relocation addend escapes matching guest memory: " + imp.name);
            } else if (info[i].system && platform) {
                Import typed = imp;
                typed.type = static_cast<std::uint8_t>(expected);
                const auto address = platform(typed);
                if (address) {
                    if (!*address && (!imp.weak || imp.addend != 0))
                        error(mod, "invalid zero platform binding: " + imp.name);
                    // The platform callback vouches for an exact approved trap
                    // or object. Unbounded addends would escape that approval.
                    if (imp.addend != 0) error(mod, "platform binding with unsupported addend: " + imp.name);
                    result = *address;
                }
            }
            if (!result) {
                if (!list_unresolved) error(mod,"unresolved guest import: "+imp.name);
                missing.insert(imp.name);
                continue;
            }
            writes.push_back({region->bytes.data() + (imp.slot - region->address), *result});
        }
        if (!missing.empty()) {
            std::string message="unresolved guest imports ("+std::to_string(missing.size())+"):";
            std::size_t shown=0;
            for (const auto name:missing) {
                if (shown++>=32) { message+=" …";break; }
                message+=" ";message+=name;
            }
            error(mod,message);
        }
    }
    for (const auto& write : writes)
        for (unsigned i = 0; i < 8; ++i)
            write.address[i] = static_cast<std::uint8_t>(write.value >> (i * 8));
    return order;
}

} // namespace swordfare::loader
