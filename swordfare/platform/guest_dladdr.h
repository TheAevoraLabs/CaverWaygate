// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../cpu/guest_machine.h"
#include "../loader/plan.h"

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace swordfare::platform {

// Minimal Bionic dladdr for loaded guest ELF modules. Metadata names live in
// read-only guest memory and stay valid for the lifetime of the guest session.
class GuestDladdr {
    using Word = cpu::GuestMachine::Address;
    struct Range { Word address, size; };
    struct Symbol { Range range; Word name; };
    struct Module {
        Word name, base;
        std::vector<Range> ranges;
        std::vector<Symbol> symbols;
    };

    static constexpr Word limit_ = 0x53000000;
    Word next_ = 0x51000000;
    std::vector<Module> modules_;
    cpu::GuestMachine& guest_;

    static bool contains(Range range, Word at, Word size = 1) {
        return size && at >= range.address && size <= range.size &&
               at - range.address <= range.size - size;
    }

public:
    explicit GuestDladdr(cpu::GuestMachine& guest) : guest_(guest) {}

    // Call only after the module's load segments have successfully been mapped,
    // and before running its initializer. Do not register import or host ranges.
    bool add_mapped_module(const loader::Plan& plan, std::string_view fallback_name = {}) {
        if (modules_.size() == 9 || plan.regions.empty()) return false;
        const std::string_view name = plan.basename.empty() ?
            (plan.soname.empty() ? fallback_name : std::string_view(plan.soname)) :
            std::string_view(plan.basename);
        if (name.empty() || name.find_first_of("/\\:") != name.npos || name == "." || name == "..") return false;
        std::vector<std::uint8_t> names;
        auto append = [&](std::string_view value) -> Word {
            if (value.empty() || value.size() > 1024 || value.find('\0') != value.npos ||
                names.size() + value.size() + 1 > limit_ - next_) return 0;
            const Word address = next_ + names.size();
            names.insert(names.end(), value.begin(), value.end());
            names.push_back(0);
            return address;
        };
        Module module{append(name), std::numeric_limits<Word>::max(), {}, {}};
        if (!module.name) return false;
        for (const auto& region : plan.regions) {
            const Word size = region.bytes.size();
            const Word address = region.address;
            if (!size || address > std::numeric_limits<Word>::max() - size ||
                (address < limit_ && address + size > 0x51000000)) return false;
            auto overlaps = [&](Range other) {
                return other.address < address + size && address < other.address + other.size;
            };
            for (const auto& loaded : modules_)
                if (std::any_of(loaded.ranges.begin(), loaded.ranges.end(), overlaps)) return false;
            if (std::any_of(module.ranges.begin(), module.ranges.end(), overlaps)) return false;
            module.base = std::min(module.base, address);
            module.ranges.push_back({address, size});
        }
        for (const auto& exp : plan.exports) {
            // Bionic reports a symbol containing the address, not merely the
            // nearest preceding symbol. Zero-sized and TLS symbols don't match.
            if (!exp.size || (exp.type != 1 && exp.type != 2)) continue;
            if (std::none_of(module.ranges.begin(), module.ranges.end(),
                [&](Range r) { return contains(r,exp.address,exp.size); })) return false;
            const Word label = append(exp.name);
            if (!label) return false;
            module.symbols.push_back({{exp.address,exp.size},label});
        }
        // Reserve room in the catalog before mapping the immutable arena.
        modules_.reserve(modules_.size()+1);
        if (!guest_.map_region(next_, names.size(), {true,false,false}, names.data(), names.size()))
            return false;
        next_ += names.size();
        modules_.push_back(std::move(module));
        return true;
    }

    bool dispatch(cpu::GuestMachine& guest) const {
        if (&guest != &guest_) return false;
        const Word address = guest.read_register(0);
        for (const auto& module : modules_) {
            if (std::none_of(module.ranges.begin(), module.ranges.end(),
                             [&](Range r) { return contains(r,address); })) continue;
            const auto found = std::find_if(module.symbols.begin(), module.symbols.end(),
                                            [&](const Symbol& s) { return contains(s.range,address); });
            const std::array<Word,4> info{{module.name,module.base,
                found == module.symbols.end() ? 0 : found->name,
                found == module.symbols.end() ? 0 : found->range.address}};
            std::array<std::uint8_t,32> bytes{};
            for (unsigned j = 0; j < info.size(); ++j)
                for (unsigned i = 0; i < 8; ++i)
                    bytes[j*8+i] = static_cast<std::uint8_t>(info[j] >> (i*8));
            const Word out = guest.read_register(1);
            return guest.can_write(out,bytes.size()) && guest.write(out,bytes.data(),bytes.size()) &&
                   guest.write_register(0,1);
        }
        return guest.write_register(0,0);
    }
};

} // namespace swordfare::platform
