// SPDX-License-Identifier: GPL-3.0-only
#include "plan.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <istream>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace swordfare::loader {
namespace {

constexpr std::uint64_t max_image = 64ull << 20;
constexpr std::uint64_t write_flag = 2;
constexpr std::uint64_t exec_flag = 1;

void read_exact(std::istream& input, void* data, std::size_t size) {
    if (!input.read(static_cast<char*>(data), static_cast<std::streamsize>(size)))
        throw std::runtime_error("truncated Swordfare runner plan");
}

std::uint64_t integer(std::istream& input) {
    std::array<std::uint8_t, 8> bytes{};
    read_exact(input, bytes.data(), bytes.size());
    std::uint64_t value = 0;
    for (unsigned i = 0; i < bytes.size(); ++i)
        value |= static_cast<std::uint64_t>(bytes[i]) << (i * 8);
    return value;
}

std::uint64_t limit(std::istream& input, std::uint64_t max, const char* message) {
    const auto value = integer(input);
    if (value > max)
        throw std::runtime_error(message);
    return value;
}

std::string name(std::istream& input) {
    const auto len = limit(input, 1024, "oversized import name");
    std::string value(static_cast<std::size_t>(len), '\0');
    read_exact(input, value.data(), value.size());
    if (value.empty() || value.find('\0') != std::string::npos)
        throw std::runtime_error("invalid import name");
    return value;
}

bool contains(const Region& r, std::uint64_t address, std::uint64_t length) {
    if (address < r.address || length > r.bytes.size())
        return false;
    return address - r.address <= r.bytes.size() - length;
}

std::uint64_t with_addend(std::uint64_t address, std::int64_t addend) {
    if (addend >= 0) {
        const auto plus = static_cast<std::uint64_t>(addend);
        if (address <= std::numeric_limits<std::uint64_t>::max() - plus)
            return address + plus;
    } else {
        // Avoid negating INT64_MIN in signed arithmetic.
        const auto minus = static_cast<std::uint64_t>(-(addend + 1)) + 1;
        if (address >= minus)
            return address - minus;
    }
    throw std::runtime_error("guest import relocation overflows");
}

} // namespace

Plan read_plan(std::istream& input) {
    std::array<char, 8> magic{};
    read_exact(input, magic.data(), magic.size());
    const bool plugin=std::memcmp(magic.data(),"SWFPLAN2",magic.size())==0;
    const bool experimental=std::memcmp(magic.data(),"SWFPLAN4",magic.size())==0;
    const bool indexed_stock=std::memcmp(magic.data(),"SWFPLAN3",magic.size())==0;
    if (!plugin && !indexed_stock && !experimental && std::memcmp(magic.data(), "SWFPLAN1", magic.size()) != 0)
        throw std::runtime_error("invalid Swordfare runner plan version");
    Plan plan;
    plan.experimental=experimental;
    plan.base = integer(input);
    if (plan.base == 0 || plan.base > std::numeric_limits<std::uint64_t>::max() - max_image)
        throw std::runtime_error("invalid guest image base");
    const auto nregions = limit(input, 128, "too many guest memory regions");
    const auto nimports = limit(input, 50000, "too many guest imports");
    const auto ninit = limit(input, 4096, "too many guest initializers");
    if (nregions == 0)
        throw std::runtime_error("missing guest memory regions");
    std::uint64_t bytes_left = max_image;
    for (std::uint64_t i = 0; i < nregions; ++i) {
        const auto address = integer(input);
        const auto size = limit(input, bytes_left, "guest image too large");
        const auto flags = limit(input, 7, "invalid ELF permissions");
        if (size == 0 || address < plan.base || address - plan.base > max_image - size ||
            ((flags & write_flag) && (flags & exec_flag)))
            throw std::runtime_error("invalid guest memory region");
        for (const auto& existing : plan.regions) {
            if (existing.address < address + size &&
                address < existing.address + existing.bytes.size())
                throw std::runtime_error("overlapping guest memory regions");
        }
        Region region{address, flags, std::vector<std::uint8_t>(static_cast<std::size_t>(size))};
        read_exact(input, region.bytes.data(), region.bytes.size());
        plan.regions.push_back(std::move(region));
        bytes_left -= size;
    }
    std::set<std::uint64_t> slots;
    for (std::uint64_t i = 0; i < nimports; ++i) {
        Import symbol{};
        symbol.slot = integer(input);
        const auto wire_addend = integer(input);
        std::memcpy(&symbol.addend, &wire_addend, sizeof wire_addend);
        symbol.kind = static_cast<std::uint32_t>(limit(input, 1026, "invalid relocation kind"));
        symbol.type = static_cast<std::uint8_t>(limit(input, 15, "invalid ELF symbol type"));
        symbol.weak = limit(input, 1, "invalid ELF binding mode") != 0;
        symbol.name = name(input);
        if ((symbol.kind != 257 && symbol.kind != 1025 && symbol.kind != 1026) ||
            !slots.insert(symbol.slot).second ||
            std::none_of(plan.regions.begin(), plan.regions.end(), [&](const auto& region) {
                return (region.flags & write_flag) && contains(region, symbol.slot, 8);
            }))
            throw std::runtime_error("invalid guest relocation slot");
        plan.imports.push_back(std::move(symbol));
    }
    for (std::uint64_t i = 0; i < ninit; ++i) {
        const auto address = integer(input);
        if (address % 4 != 0 ||
            std::none_of(plan.regions.begin(), plan.regions.end(), [&](const auto& region) {
                return (region.flags & exec_flag) && contains(region, address, 4);
            }))
            throw std::runtime_error("initializer is outside guest executable memory");
        plan.initializers.push_back(address);
    }
    if (plugin || indexed_stock || experimental) {
        plan.basename=name(input);
        plan.soname=name(input);
        const auto deps=limit(input,128,"too many guest dependencies");
        for(std::uint64_t i=0;i<deps;++i) plan.needed.push_back(name(input));
        const auto exports=limit(input,32768,"too many guest exports");
        for(std::uint64_t i=0;i<exports;++i) {
            auto symbol=name(input);
            const auto address=integer(input),size=integer(input);
            const auto type=static_cast<std::uint8_t>(limit(input,2,"invalid guest export type"));
            if(type!=1 && type!=2) throw std::runtime_error("invalid guest export type");
            if ((indexed_stock || experimental) && ((type==2 && address%4) ||
                std::none_of(plan.regions.begin(),plan.regions.end(),[&](const auto& r){
                    return (type!=2 || (r.flags&exec_flag)) && (r.flags&4) &&
                           contains(r,address,std::max<std::uint64_t>(size,type==2?4:1));
                }))) throw std::runtime_error("stock export is outside its guest segment");
            plan.exports.push_back({std::move(symbol),address,size,type});
        }
    }
    if (indexed_stock) {
        plan.stock_sha256=name(input);
        plan.stock_build_id=name(input);
        plan.stock_file_size=limit(input,max_image,"oversized stock ELF");
        const auto hex=[](const std::string& v){return v.find_first_not_of("0123456789abcdef")==std::string::npos;};
        if (plan.basename!="libswordigo.so" || !plan.stock_file_size ||
            plan.stock_sha256.size()!=64 || !hex(plan.stock_sha256) ||
            plan.stock_build_id.size()<16 || plan.stock_build_id.size()>128 ||
            plan.stock_build_id.size()%2 || !hex(plan.stock_build_id) ||
            plan.exports.empty()) throw std::runtime_error("invalid stock export inventory");
    }
    if (experimental && (plan.base!=0x01000000 || plan.basename!="experimental.so" || plan.exports.empty()))
        throw std::runtime_error("invalid experimental guest inventory");
    if (input.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("trailing data in Swordfare runner plan");
    return plan;
}

std::vector<std::string> relocate_imports(Plan& plan, const ResolveImport& resolve) {
    struct Write { std::uint8_t* slot; std::uint64_t value; };
    std::vector<Write> writes;
    std::set<std::string> missing;
    for (const auto& entry : plan.imports) {
        auto region = std::find_if(plan.regions.begin(), plan.regions.end(), [&](const auto& candidate) {
            return (candidate.flags & write_flag) && contains(candidate, entry.slot, 8);
        });
        if (region == plan.regions.end())
            throw std::runtime_error("guest relocation no longer references writable memory");
        if (const auto resolved = resolve(entry)) {
            const auto value = with_addend(*resolved, entry.addend);
            writes.push_back({region->bytes.data() + (entry.slot - region->address), value});
        } else {
            missing.insert(entry.name);
        }
    }
    if (!missing.empty())
        return {missing.begin(), missing.end()};
    for (const auto& write : writes) {
        for (unsigned i = 0; i < 8; ++i)
            write.slot[i] = static_cast<std::uint8_t>(write.value >> (i * 8));
    }
    return {};
}

} // namespace swordfare::loader
