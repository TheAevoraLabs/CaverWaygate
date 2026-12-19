// SPDX-License-Identifier: GPL-3.0-only
#include "multi_link.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

using namespace swordfare::loader;
#define CHECK(x) do { if (!(x)) { std::cerr << #x << " line " << __LINE__ << '\n'; std::abort(); } } while (0)

namespace {
Plan plan(uint64_t base) {
    Plan p;
    p.base = base;
    p.regions = {{base, 5, std::vector<uint8_t>(64)}, {base+0x1000, 6, std::vector<uint8_t>(64, 0xa5)}};
    p.initializers = {base+4};
    return p;
}

uint64_t at(const Plan& p, unsigned offset) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= uint64_t(p.regions[1].bytes.at(offset+i)) << (8*i);
    return v;
}
constexpr uint64_t unpatched = 0xa5a5a5a5a5a5a5a5ul;

template<typename F>
void rejects(std::string_view why, F fn) {
    try {
        fn();
    } catch (const std::runtime_error& e) {
        CHECK(std::string_view(e.what()).find(why) != std::string_view::npos);
        return;
    }
    CHECK(false);
}
} // namespace

int main() {
    Plan app = plan(0x10000), mid = plan(0x20000), dep = plan(0x30000), other = plan(0x40000);
    app.imports = {
        {app.base+0x1000, 0, 1026, 0, false, "fun"},
        {app.base+0x1008, 1, 257, 1, false, "data"},
        {app.base+0x1010, 0, 1026, 2, false, "malloc"},
        {app.base+0x1018, 0, 1025, 1, true, "optional"},
    };
    mid.imports = {{mid.base+0x1000, 0, 1026, 2, false, "fun"}};
    const std::vector<LinkModule> mods{
        {"app.so", "", {"middle.so"}, &app, {}},
        {"mid.so", "middle.so", {"dep.so"}, &mid, {}},
        {"dep.so", "", {"libc.so"}, &dep, {{"fun",dep.base+16,12,2},{"data",dep.base+0x1000,8,1}}},
        {"other.so", "", {}, &other, {{"fun",other.base+16,12,2}}},
    };
    const IsSystemLibrary sys = [](std::string_view lib) { return lib == "libc.so"; };
    unsigned asks = 0;
    const ResolveImport bridge = [&](const Import& imp) -> std::optional<uint64_t> {
        ++asks;
        if (imp.name == "malloc" && imp.type == 2 && !imp.weak) return 0x800000;
        if (imp.name == "optional" && imp.type == 1 && imp.weak) return 0;
        return std::nullopt;
    };
    CHECK(link_modules({}, {}, {}).empty());
    CHECK((link_modules(mods, sys, bridge) == std::vector<std::size_t>{2,1,0,3}));
    CHECK(asks == 2);
    CHECK(at(app,0) == dep.base+16 && at(mid,0) == dep.base+16);
    CHECK(at(app,8) == dep.base+0x1001 && at(app,16) == 0x800000 && at(app,24) == 0);

    auto check = [&](std::string_view why, auto alter) {
        app.regions[1].bytes.assign(64,0xa5);
        mid.regions[1].bytes.assign(64,0xa5);
        auto copy = mods;
        const auto saved_app = app;
        const auto saved_dep = dep;
        const auto asked_before = asks;
        alter(copy);
        rejects(why,[&] { link_modules(copy,sys,bridge); });
        CHECK(at(app,0) == unpatched && at(mid,0) == unpatched);
        app = saved_app;
        dep = saved_dep;
        return asks - asked_before;
    };
    CHECK(check("missing DT_NEEDED",[](auto& scans) { scans[1].needed={"unavailable.so"}; }) == 0);
    CHECK(check("cycle",[](auto& scans) { scans[2].needed.push_back("app.so"); }) == 0);
    CHECK(check("duplicate module identity",[](auto& scans) { scans[3].soname = "middle.so"; }) == 0);
    CHECK(check("reserved module identity",[](auto& scans) { scans[3].soname = "libc.so"; }) == 0);
    CHECK(check("ambiguous dependency export",[](auto& scans) { scans[0].needed.push_back("other.so"); }) == 0);
    CHECK(check("unresolved guest import",[](auto& scans) { scans[2].needed.clear(); }) == 0);
    CHECK(check("ABI import/export type mismatch",[&](auto&) {
        app.imports[1].name = "fun";
    }) == 0);
    CHECK(check("export outside matching guest memory",[&](auto& scans) {
        scans[2].exports[0].address = dep.base + 0x1000;
    }) == 0);
    CHECK(check("export outside matching guest memory",[&](auto& scans) {
        scans[2].exports[1].size = std::numeric_limits<uint64_t>::max();
    }) == 0);
    CHECK(check("relocation addend escapes",[&](auto&) {
        app.imports[0].addend = std::numeric_limits<int64_t>::min();
    }) == 0);
    CHECK(check("platform binding with unsupported addend",[&](auto&) { app.imports[2].addend = 4; }) == 1);
    CHECK(check("unresolved guest import",[&](auto&) { app.imports[3].name = "missing"; }) == 2);
    CHECK(check("overlapping guest memory",[&](auto& scans) {
        dep.base = app.base;
        for (auto& r : dep.regions) r.address -= 0x20000;
        dep.initializers[0] -= 0x20000;
        for (auto& exp : scans[2].exports) exp.address -= 0x20000;
    }) == 0);
    std::cout << "Guest multi-link graph, typed relocation, transactional failure and scope tests passed\n";
}
