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
    auto call = [&](uint64_t addr, uint64_t a, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0) {
        const auto r = g.call(code, {a, b, c, d, 0, 0, 0, addr});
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
    const auto ac=bind("access"), cm=bind("chmod");
    CHECK(call(ac,path((assets/"scene").native()),4)==0);
    CHECK(call(ac,path((assets/"scene").native()),2)==-1 && err()==EROFS);
    CHECK(call(ac,path("missing"),0)==-1 && err()==ENOENT);
    CHECK(call(ac,path("filelink"),0)==-1 && err()==EACCES);
    CHECK(call(cm,path((assets/"scene").native()),0700)==-1 && err()==EROFS);
    CHECK(call(cm,path("files"),0777)==0);
    CHECK((fs::status(state/"files").permissions() & fs::perms::others_all)==fs::perms::none);
    CHECK(call(op, path((assets / "scene").native()), 040000) == -1 && err() == ENOTDIR);
    const auto file = call(op, path("files/save"), 0102, 0600); CHECK(file == 3);
    CHECK(g.write(data + 512, "state", 5));
    CHECK(call(wr, file, data + 512, 5) == 5);
    CHECK(call(ls, file, 0, 0) == 0);
    CHECK(call(rd, file, data + 512, 5) == 5);
    char out[5]; CHECK(g.read(data + 512, out, 5) && std::memcmp(out, "state", 5) == 0);
    CHECK(call(cl, file) == 0 && call(cl, file) == -1 && err() == EBADF);
    const auto od = bind("opendir"), dr = bind("readdir"), dr64 = bind("readdir64"), dc = bind("closedir");
    CHECK(call(od, path("/etc"), 0) == 0 && err() == EACCES);
    CHECK(call(od, path("../escape"), 0) == 0 && err() == EACCES);
    CHECK(call(od, path("dirlink"), 0) == 0);
    CHECK(call(od, path("dirlink/."), 0) == 0);
    CHECK(call(od, path("files/save"), 0) == 0 && err() == ENOTDIR);
    const auto save_dir = call(od, path("/data/user/0/com.touchfoo.swordigo/files"));
    const auto asset_dir = call(od, path(assets.native()));
    CHECK(save_dir > 0 && asset_dir > 0 && save_dir != asset_dir);
    const auto first_record = call(dr, save_dir);
    CHECK(first_record > 0);
    std::array<uint8_t, 280> first_bytes{}, after_other{};
    CHECK(g.read(first_record, first_bytes.data(), first_bytes.size()));
    const auto asset_record = call(dr64, asset_dir);
    CHECK(asset_record > 0 && asset_record != first_record);
    CHECK(g.read(first_record, after_other.data(), after_other.size()) && first_bytes == after_other);
    auto scan = [&](int64_t dir, int64_t entry, uint64_t fn, const char* target) {
        bool found = false;
        for (int j = 0; j < 4 && entry; ++j) {
            std::array<uint8_t, 280> bytes{};
            CHECK(g.read(entry, bytes.data(), bytes.size()));
            CHECK(bytes[274] == 0);
            const auto* filename = reinterpret_cast<const char*>(bytes.data() + 19);
            const auto reclen = unsigned(bytes[16]) | (unsigned(bytes[17]) << 8);
            CHECK(reclen >= 20 + std::strlen(filename) && reclen <= 280 && reclen % 8 == 0);
            if (std::strcmp(filename, target) == 0) {
                CHECK(bytes[18] == 8 || bytes[18] == 0); // DT_REG or unknown
                found = true;
            }
            entry = call(fn, dir);
        }
        CHECK(found && entry == 0);
    };
    scan(save_dir, first_record, dr, "save");
    scan(asset_dir, asset_record, dr64, "scene");
    const auto before_eof = err();
    CHECK(call(dr, save_dir) == 0 && err() == before_eof);
    CHECK(call(dc, save_dir) == 0 && call(dr, save_dir) == 0 && err() == EBADF);
    CHECK(call(dc, save_dir) == -1 && err() == EBADF);
    CHECK(call(dc, asset_dir) == 0);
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
    const auto fo = bind("fopen"), fc = bind("fclose"), rd_file = bind("fread"), wr_file = bind("fwrite"),
               reset = bind("freopen"), flush = bind("fflush"), tell = bind("ftello"), seek = bind("fseeko"),
               eof = bind("feof"), ferr = bind("ferror"), putc = bind("fputc"), puts = bind("fputs"),
               getc = bind("getc"), ungetc = bind("ungetc");
    auto text = [&](uint64_t addr, const std::string& value) {
        CHECK(g.write(addr, value.c_str(), value.size() + 1));
        return addr;
    };
    constexpr uint64_t buf = data + 512;
    const auto fs_handle = call(fo, path("files/stdio"), text(buf, "w+b")); CHECK(fs_handle > 0 && fs_handle != stream);
    CHECK(g.write(buf, "four", 4));
    CHECK(call(wr_file, buf, 2, 2, fs_handle) == 2);
    CHECK(call(putc, '!', fs_handle) == '!');
    CHECK(call(puts, text(buf, ""), fs_handle) >= 0);
    CHECK(call(flush, 0) == 0);
    CHECK(call(tell, fs_handle) == 5 && call(seek, fs_handle, 0, SEEK_SET) == 0);
    CHECK(call(getc, fs_handle) == 'f' && call(ungetc, 'f', fs_handle) == 'f');
    CHECK(call(rd_file, 1, 1, 5, fs_handle) == 0 && err() == EFAULT);
    CHECK(call(rd_file, buf, 2, 3, fs_handle) == 2);
    CHECK(g.read(buf, out, 5) && std::memcmp(out, "four!", 5) == 0);
    CHECK(call(eof, fs_handle) != 0 && call(ferr, fs_handle) == 0);
    CHECK(call(reset, path((assets / "scene").native()), text(buf, "rb"), fs_handle) == fs_handle);
    const auto fgets=bind("fgets");
    CHECK(call(fgets,buf,3,fs_handle)==static_cast<int64_t>(buf));
    CHECK(g.read(buf,out,3) && std::memcmp(out,"he\0",3)==0);
    CHECK(call(fgets,buf,8,fs_handle)==static_cast<int64_t>(buf));
    CHECK(g.read(buf,out,4) && std::memcmp(out,"llo\0",4)==0);
    CHECK(call(fgets,buf,8,fs_handle)==0);
    CHECK(call(seek,fs_handle,0,SEEK_SET)==0);
    CHECK(call(rd_file, buf, 1, 5, fs_handle) == 5);
    CHECK(g.read(buf, out, 5) && std::memcmp(out, "hello", 5) == 0);
    CHECK(call(fc, fs_handle) == 0 && call(fc, fs_handle) == -1 && err() == EBADF);
    CHECK(call(fo, path("dirlink/scene"), text(buf, "wb")) == 0);
    CHECK(call(fo, path((assets / "scene").native()), text(buf, "r+")) == 0 && err() == EROFS);
    fs::create_hard_link(assets / "scene", state / "hardlink");
    CHECK(call(fo, path("hardlink"), text(buf, "wb")) == 0 && err() == EACCES);
    CHECK(fs::file_size(assets / "scene") == 5);
    CHECK(call(puts, text(buf, ""), 0x29001020 + 152) >= 0);
    CHECK(call(fc, 0x29001020 + 152) == -1 && err() == EBADF);
    CHECK(call(rd_file, buf, 1, 5, 0x29001020) == 0 && err() == ENOTSUP);
    const auto ren = bind("rename"), rem = bind("remove");
    { std::ofstream f(state / "files/current"); f << "stale"; }
    { std::ofstream f(state / "files/pending"); f << "fresh"; }
    const auto stale = call(op, path("files/current"), 0);
    CHECK(stale >= 3);
    CHECK(call(ren, path("files/pending"), text(buf, "files/current")) == 0);
    CHECK(call(st, path("files/pending"), buf) == -1 && err() == ENOENT);
    CHECK(call(rd, stale, buf, 5) == 5);
    CHECK(g.read(buf, out, 5) && std::memcmp(out, "stale", 5) == 0);
    const auto latest = call(op, path("files/current"), 0);
    CHECK(latest >= 3 && latest != stale);
    CHECK(call(rem, path("files/current")) == 0);
    CHECK(call(rd, latest, buf, 5) == 5);
    CHECK(g.read(buf, out, 5) && std::memcmp(out, "fresh", 5) == 0);
    CHECK(call(cl, latest) == 0 && call(cl, stale) == 0);
    CHECK(call(rem, path("files/current")) == -1 && err() == ENOENT);
    CHECK(call(rem, path((assets / "scene").native())) == -1 && err() == EROFS);
    CHECK(call(rem, path("filelink")) == -1 && err() == EACCES);
    CHECK(call(ren, path("files/save"), text(buf, "filelink")) == -1 && err() == EACCES);
    CHECK(call(ren, path("files/save"), text(buf, "../escape")) == -1 && err() == EACCES);
    CHECK(call(ren, path("files/save"), text(buf, (assets / "scene").native())) == -1 && err() == EROFS);
    CHECK(call(rem, path(".")) == -1 && err() == EBUSY);
    CHECK(call(mk, path("empty"), 0700) == 0 && call(rem, path("empty")) == 0);
    CHECK(call(rem, path("files")) == -1 && err() == ENOTEMPTY);
    const auto ext = base / "overlay";
    const auto second = base / "overlay2";
    const auto spare = base / "overlay3";
    CHECK(fs::create_directory(ext) && fs::create_directory(second) && fs::create_directory(spare));
    { std::ofstream f(ext / "scene"); f << "kiwi!"; }
    { std::ofstream f(second / "scene"); f << "other"; }
    fs::create_symlink(assets / "scene", ext / "symlink");
    fs::create_directory_symlink(assets, ext / "dirlink");
    CHECK(!files.open_asset_fd(ext / "scene"));
    CHECK(!files.allow_asset_overlay(state));
    CHECK(!files.allow_asset_overlay(base));
    CHECK(!files.allow_asset_overlay(state / "files"));
    CHECK(!files.allow_asset_overlay(ext / "dirlink"));
    CHECK(files.allow_asset_overlay(ext) && files.allow_asset_overlay(ext));
    CHECK(files.allow_asset_overlay(second) && !files.allow_asset_overlay(spare));
    const auto overlay_fd = files.open_asset_fd(ext / "scene"); CHECK(overlay_fd);
    CHECK(call(rd, *overlay_fd, buf, 5) == 5);
    CHECK(g.read(buf, out, 5) && std::memcmp(out, "kiwi!", 5) == 0);
    CHECK(call(wr, *overlay_fd, buf, 5) == -1 && err() == EBADF);
    CHECK(call(cl, *overlay_fd) == 0);
    const auto secondary_fd = files.open_asset_fd(second / "scene"); CHECK(secondary_fd);
    CHECK(call(rd, *secondary_fd, buf, 5) == 5);
    CHECK(g.read(buf, out, 5) && std::memcmp(out, "other", 5) == 0);
    CHECK(call(cl, *secondary_fd) == 0);
    CHECK(!files.open_asset_fd(ext / "symlink"));
    CHECK(!files.open_asset_fd(ext / "dirlink" / "scene"));
    CHECK(!files.open_asset_fd(ext / "../assets" / "scene"));
    CHECK(!files.open_asset_fd("scene"));
    CHECK(call(st, path((ext / "scene").native()), buf) == -1 && err() == EACCES);
    CHECK(call(fo, path((ext / "scene").native()), text(buf, "wb")) == 0 && err() == EACCES);
    CHECK(call(rem, path((ext / "scene").native())) == -1 && err() == EACCES);
    CHECK(fs::file_size(ext / "scene") == 5);
    CHECK(files.allow_asset_overlay(ext,32,true) && files.allow_asset_overlay(second,32,true));
    auto layered = call(op,path("resources/scene"),0);
    CHECK(layered==3 && call(rd,layered,buf,5)==5);
    CHECK(g.read(buf,out,5) && std::memcmp(out,"kiwi!",5)==0);
    CHECK(call(cl,layered)==0);
    CHECK(call(op,path((assets/"scene").native()),0101,0600)==-1 && err()==EROFS);
    CHECK(call(st,path("resources/symlink"),buf)==-1 && err()==EACCES);
    std::ofstream(second/"secondary-only") << "other";
    layered=call(op,path((assets/"secondary-only").native()),0);
    CHECK(layered==3 && call(rd,layered,buf,5)==5);
    CHECK(g.read(buf,out,5) && std::memcmp(out,"other",5)==0);
    CHECK(call(cl,layered)==0);
    const auto documents = base / "shared-docs";
    CHECK(fs::create_directory(documents));
    CHECK(!files.use_shared_documents(base) && !files.use_shared_documents(state));
    CHECK(!files.use_shared_documents(assets) && !files.use_shared_documents(ext));
    CHECK(!files.use_shared_documents(state/"files") && !files.use_shared_documents(base/"absent"));
    fs::create_directory_symlink(documents,base/"shared-link");
    CHECK(!files.use_shared_documents(base/"shared-link"));
    CHECK(files.use_shared_documents(documents) && files.use_shared_documents(documents));
    CHECK(!files.allow_asset_overlay(documents));
    fs::create_symlink(state/"files"/"save",documents/"linked");
    fs::create_hard_link(state/"files"/"save",documents/"hardlinked");
    const std::string save_root="/data/user/0/com.touchfoo.swordigo/files/Documents/";
    CHECK(call(op,path(save_root+"linked"),0)==-1 && err()==EACCES);
    CHECK(call(op,path(save_root+"hardlinked"),0)==-1 && err()==EACCES);
    CHECK(call(op,path(save_root+"../save"),0)==-1 && err()==EACCES);
    CHECK(call(op,path((documents/"existing").native()),0101,0600)==-1 && err()==EACCES);
    auto tmp=call(op,path("files/Documents/pending"),0101,0600);
    CHECK(tmp>=3 && g.write(buf,"kept!",5));
    CHECK(call(wr,tmp,buf,5)==5 && call(cl,tmp)==0);
    CHECK(call(ren,path("files/Documents/pending"),text(buf,"files/new-save"))==-1 && err()==EXDEV);
    fs::create_directories(state/"cache");
    std::ofstream(state/"cache"/"fixture.gplayer") << "new progress";
    CHECK(call(ren,path("cache/fixture.gplayer"),text(buf,"files/Documents/other.gplayer"))==-1 && err()==EXDEV);
    CHECK(call(ren,path("cache/fixture.gplayer"),text(buf,"files/Documents/fixture.gplayer"))==0);
    CHECK(!fs::exists(state/"cache"/"fixture.gplayer") &&
          fs::file_size(documents/"fixture.gplayer")==12);
    CHECK(call(ren,path("files/Documents/fixture.gplayer"),text(buf,"cache/fixture.gplayer"))==-1 && err()==EXDEV);

    CHECK(call(ren,path("files/Documents/pending"),text(buf,(save_root+"save").c_str()))==0);
    CHECK(fs::exists(documents/"save") && !fs::exists(state/"files"/"Documents"/"save"));
    CHECK(call(rem,path("files/Documents"))==-1 && err()==EBUSY);
    auto saved=call(op,path(save_root+"save"),0);
    CHECK(saved>=3 && call(rd,saved,buf,5)==5);
    CHECK(g.read(buf,out,5) && std::memcmp(out,"kept!",5)==0);
    CHECK(call(cl,saved)==0);
    const auto modpkg=base/"package", moddata=base/"instance-mod";
    CHECK(fs::create_directory(modpkg) && fs::create_directories(moddata/"data") &&
          fs::create_directory(moddata/"saves"));
    { std::ofstream f(modpkg/"armory.toml"); f<<"test!"; }
    CHECK(!files.mount_kiwi_mod("../bad",modpkg,moddata));
    CHECK(!files.mount_kiwi_mod("example",modpkg,state));
    CHECK(files.mount_kiwi_mod("example",modpkg,moddata));
    CHECK(!files.allow_asset_overlay(moddata));
    const std::string prefix="/sdcard/Android/data/net.kiwi.launcher/files/mods/";
    CHECK(call(op,path(prefix+"unknown/armory.toml"),0)==-1 && err()==EACCES);
    CHECK(call(op,path(prefix+"example/../armory.toml"),0)==-1 && err()==EACCES);
    CHECK(call(op,path(prefix+"example/armory.toml"),0101,0600)==-1 && err()==EROFS);
    const auto pkg=call(op,path(prefix+"example/armory.toml"),0);
    CHECK(pkg>=3 && call(rd,pkg,buf,5)==5);
    CHECK(g.read(buf,out,5) && std::memcmp(out,"test!",5)==0);
    CHECK(call(cl,pkg)==0);
    const std::string alias="/data/data/net.kiwi.launcher/files/mods/example/";
    const auto datafile=call(op,path(alias+"data/pending"),0101,0600);
    CHECK(datafile>=3 && call(wr,datafile,buf,5)==5 && call(cl,datafile)==0);
    CHECK(call(ren,path(alias+"data/pending"),text(buf,alias+"saves/pending"))==-1 && err()==EXDEV);
    CHECK(call(ren,path(alias+"data/pending"),text(buf,alias+"data/current"))==0);
    CHECK(fs::file_size(moddata/"data"/"current")==5 && !fs::exists(modpkg/"data"));
    fs::create_symlink(modpkg/"armory.toml",moddata/"data"/"escaped");
    CHECK(call(op,path(alias+"data/escaped"),0)==-1 && err()==EACCES);
    std::cout << "Guest stat/mkdir/rename/remove, file/stdio/gzip round-trips, read-only asset overlays, sandbox paths and shared FD/stdio lifetime checks passed\n";
}
