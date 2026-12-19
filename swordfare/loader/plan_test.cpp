// SPDX-License-Identifier: GPL-3.0-only
#include "plan.h"

#include <cassert>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace swordfare::loader;

namespace {
void word(std::ostream& output, std::uint64_t n) {
    for (unsigned i = 0; i < 8; ++i)
        output.put(static_cast<char>((n >> (i * 8)) & 0xff));
}

void region(std::ostream& output, std::uint64_t address, std::uint64_t flags) {
    word(output, address);
    word(output, 16);
    word(output, flags);
    output.write("\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16);
}

void import(std::ostream& out, std::uint64_t slot, std::uint64_t addend,
            bool weak, const std::string& name) {
    word(out, slot);
    word(out, addend);
    word(out, 257);
    word(out, 2);
    word(out, weak);
    word(out, name.size());
    out.write(name.data(), static_cast<std::streamsize>(name.size()));
}

std::string fixture(std::uint64_t init = 0x10004, std::uint64_t second = 0x10208) {
    std::ostringstream out;
    out.write("SWFPLAN1", 8);
    word(out, 0x10000); word(out, 2); word(out, 2); word(out, 1);
    region(out, 0x10000, 5);
    region(out, 0x10200, 6);
    import(out, 0x10200, 4, false, "a");
    import(out, second, static_cast<std::uint64_t>(-4), true, "b");
    word(out, init);
    return out.str();
}

Plan parse(const std::string& bytes) {
    std::istringstream input(bytes);
    return read_plan(input);
}

bool invalid(const std::string& bytes) {
    try {
        (void)parse(bytes);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--inspect-stdin") {
        auto plan = read_plan(std::cin);
        std::cout << "runner_plan segments=" << plan.regions.size()
                  << " import_fixups=" << plan.imports.size()
                  << " initializers=" << plan.initializers.size() << '\n';
        return 0;
    }
    auto plan = parse(fixture());
    assert(plan.initializers.size() == 1 && plan.initializers.front() == 0x10004);
    assert(plan.imports[1].weak && plan.imports[1].addend == -4);
    auto missing = relocate_imports(plan, [](const Import& item) -> std::optional<std::uint64_t> {
        if (item.name == "a") return 0x20;
        return std::nullopt;
    });
    assert((missing == std::vector<std::string>{"b"}));
    assert(plan.regions[1].bytes[0] == 0 && plan.regions[1].bytes[8] == 0);
    missing = relocate_imports(plan, [](const Import&) { return 0x20; });
    assert(missing.empty());
    assert(plan.regions[1].bytes[0] == 0x24 && plan.regions[1].bytes[8] == 0x1c);
    assert(invalid(fixture(0x10200)));
    assert(invalid(fixture(0x10004, 0x10008)));
    assert(invalid(fixture(0x10004, 0x10200)));
    assert(invalid(fixture() + "x"));
    assert(invalid(fixture().substr(0, 80)));
}
