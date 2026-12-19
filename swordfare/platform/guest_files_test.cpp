#include "swordfare/platform/guest_files.h"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>

using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;
using swordfare::platform::GuestFiles;
namespace fs = std::filesystem;
#define CHECK(x) do { if (!(x)) { std::cerr << #x << " line " << __LINE__ << '\n'; std::abort(); } } while (0)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const fs::path base = fs::absolute(argv[1]);
    const auto state = base / "state";
    const auto assets = base / "assets";
    CHECK(fs::create_directory(state) && fs::create_directory(assets));
    { std::ofstream f(assets / "scene"); f << "hello"; }
    fs::create_symlink(assets / "scene", state / "filelink");
    fs::create_directory_symlink(assets, state / "dirlink");

    GuestMachine g;
    constexpr uint64_t code = 0x10000, data = 0x20000;
    constexpr uint8_t jump[] = {0xe0, 0x00, 0x1f, 0xd6}; // br x7
    CHECK(g.map_region(code, 4096, {true, false, true}, jump, sizeof(jump)));
    CHECK(g.map_region(data, 8192, {true, true, false}));
    CHECK(g.configure_thread(data + 8192));
    GuestFiles files(g, data, state, assets);
    size_t i = 0;
    auto bind = [&](const char* name) {
        const auto cb = files.dispatch(name);
        const auto addr = GuestMachine::import_begin + (i++ * 4);
        CHECK(cb && g.bind_import(addr, *cb));
        return addr;
    };
    const auto mk = bind("mkdir"), st = bind("stat"), op = bind("open"),
               rd = bind("read"), wr = bind("write"), cl = bind("close"), ls = bind("lseek");
    const auto gzo = bind("gzdopen"), gzc = bind("gzclose"), gzr = bind("gzread"), gzw = bind("gzwrite");
    auto call = [&](uint64_t addr, uint64_t a, uint64_t b = 0, uint64_t c = 0) {
        const auto r = g.call(code, {a, b, c, 0, 0, 0, 0, addr});
        CHECK(r.status == CallStatus::returned);
        return static_cast<int64_t>(r.value);
    };
    auto path = [&](const std::string& p) { CHECK(g.write(data + 16, p.c_str(), p.size() + 1)); return data + 16; };
    auto err = [&] { uint32_t e; CHECK(g.read(data, &e, sizeof(e))); return e; };
    CHECK(call(mk, path("/data/user/0/com.touchfoo.swordigo/files"), 0700) == 0);
    CHECK(call(st, path("files"), data + 512) == 0);
    uint32_t mode; CHECK(g.read(data + 512 + 16, &mode, sizeof(mode)) && S_ISDIR(mode));
    std::array<uint8_t, 8> trailing; trailing.fill(0x7c);
    CHECK(g.write(data + 512 + 128, trailing.data(), trailing.size()));
    CHECK(call(st, path("files"), data + 512) == 0);
    std::array<uint8_t, 8> check{}; CHECK(g.read(data + 512 + 128, check.data(), check.size()));
    CHECK(check == trailing);
    CHECK(call(mk, path("../escape"), 0700) == -1 && err() == EACCES);
    CHECK(call(st, path("/etc/passwd"), data + 512) == -1 && err() == EACCES);
    CHECK(call(op, path("filelink"), 0) == -1 && err() == EACCES);
    CHECK(call(op, path("dirlink/scene"), 0) == -1);
    CHECK(call(op, path((assets / "scene").native()), 1) == -1 && err() == EROFS);
    CHECK(call(op, path((assets / "scene").native()), 040000) == -1 && err() == ENOTDIR);
    const auto file = call(op, path("files/save"), 0102, 0600); CHECK(file == 3);
    CHECK(g.write(data + 512, "state", 5));
    CHECK(call(wr, file, data + 512, 5) == 5);
    CHECK(call(ls, file, 0, 0) == 0);
    CHECK(call(rd, file, data + 512, 5) == 5);
    char out[5]; CHECK(g.read(data + 512, out, 5) && std::memcmp(out, "state", 5) == 0);
    CHECK(call(cl, file) == 0 && call(cl, file) == -1 && err() == EBADF);
    const auto shared = files.open_asset_fd(assets / "scene"); CHECK(shared == 3);
    CHECK(!files.open_asset_fd(assets / "../state/filelink"));
    CHECK(call(rd, *shared, data + 512, 5) == 5);
    CHECK(g.read(data + 512, out, 5) && std::memcmp(out, "hello", 5) == 0);
    CHECK(call(cl, *shared) == 0);
    const auto gzfd = call(op, path("files/save.gz"), 01101, 0600); CHECK(gzfd == 3);
    const auto stream = call(gzo, gzfd, path("wb6")); CHECK(stream > 0);
    CHECK(call(cl, gzfd) == -1 && err() == EBADF);
    const auto separate = files.open_asset_fd(assets / "scene"); CHECK(separate == 4);
    CHECK(call(cl, *separate) == 0);
    CHECK(g.write(data + 512, "sword", 5));
    CHECK(call(gzw, stream, data + 512, 5) == 5);
    CHECK(call(gzc, stream) == 0);
    CHECK(call(gzc, stream) == -2); // Z_STREAM_ERROR
    fs::copy_file(state / "files/save.gz", assets / "scene.gz");
    const auto gzasset = files.open_asset_fd(assets / "scene.gz"); CHECK(gzasset == 3);
    CHECK(call(gzo, *gzasset, path("wb")) == 0 && err() == EBADF);
    const auto reader = call(gzo, *gzasset, path("rb")); CHECK(reader > 0 && reader != stream);
    CHECK(call(gzr, reader, 1, 5) == -1 && err() == EFAULT);
    CHECK(call(gzr, reader, data + 512, 5) == 5);
    CHECK(g.read(data + 512, out, 5) && std::memcmp(out, "sword", 5) == 0);
    CHECK(call(gzr, reader, data + 512, 5) == 0);
    CHECK(call(gzc, reader) == 0);
    CHECK(!files.dispatch("fopen"));
    std::cout << "Guest stat/mkdir, file round-trip, sandbox path and shared asset FD checks passed\n";
}
