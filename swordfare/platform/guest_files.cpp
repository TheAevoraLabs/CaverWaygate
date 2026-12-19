#include "swordfare/platform/guest_files.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <dirent.h>
#include <limits>
#include <map>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <zlib.h>

namespace swordfare::platform {
namespace {
using Guest = cpu::GuestMachine;
using Word = Guest::Address;

class Fd {
    int fd_ = -1;
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    ~Fd() { if (fd_ >= 0) { const int e = errno; ::close(fd_); errno = e; } }
    Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) { Fd old(std::exchange(fd_, std::exchange(other.fd_, -1))); }
        return *this;
    }
    int get() const { return fd_; }
    int release() { return std::exchange(fd_, -1); }
    explicit operator bool() const { return fd_ >= 0; }
};

constexpr size_t path_limit = 4096;
// Guest runner's Bionic ARM64 stdio object layout. No host FILE* is exported.
constexpr Word stdin_cookie = 0x29001020;
constexpr Word stdout_cookie = stdin_cookie + 152;
constexpr Word stderr_cookie = stdout_cookie + 152;
constexpr size_t transfer_limit = 1024 * 1024;
constexpr size_t stream_transfer_limit = 16 * transfer_limit;
constexpr std::string_view stdio_names[] = {
    "fopen", "fopen64", "freopen", "fclose", "fileno", "fflush", "fread", "fwrite", "fgets",
    "feof", "ferror", "clearerr", "fseek", "fseeko", "fseeko64", "ftell",
    "ftello", "ftello64", "rewind", "fputs", "fputc", "putc", "getc", "fgetc", "ungetc",
};

bool is_stdio(std::string_view name) {
    return std::find(std::begin(stdio_names), std::end(stdio_names), name) != std::end(stdio_names);
}
constexpr int dir_flags = O_CLOEXEC | O_NOFOLLOW | O_DIRECTORY;

// Android Bionic ARM64 struct stat. Encode explicitly, never copy host stat.
template <typename T, size_t N>
void put(std::array<uint8_t, N>& b, size_t off, T value) {
    auto v = static_cast<uint64_t>(value);
    for (size_t i = 0; i < sizeof(T); ++i) b[off + i] = static_cast<uint8_t>(v >> (8 * i));
}
std::array<uint8_t, 128> encode_stat(const struct stat& s) {
    std::array<uint8_t, 128> b{};
    put<uint64_t>(b, 0, s.st_dev); put<uint64_t>(b, 8, s.st_ino);
    put<uint32_t>(b, 16, s.st_mode); put<uint32_t>(b, 20, s.st_nlink);
    // Guest uid/gid are synthetic and do not disclose the host account.
    put<uint32_t>(b, 24, 10000); put<uint32_t>(b, 28, 10000);
    put<uint64_t>(b, 32, s.st_rdev); put<int64_t>(b, 48, s.st_size);
    put<int32_t>(b, 56, s.st_blksize); put<int64_t>(b, 64, s.st_blocks);
    put<int64_t>(b, 72, s.st_atim.tv_sec); put<uint64_t>(b, 80, s.st_atim.tv_nsec);
    put<int64_t>(b, 88, s.st_mtim.tv_sec); put<uint64_t>(b, 96, s.st_mtim.tv_nsec);
    put<int64_t>(b, 104, s.st_ctim.tv_sec); put<uint64_t>(b, 112, s.st_ctim.tv_nsec);
    return b;
}

bool split(const std::filesystem::path& p, std::vector<std::string>& components) {
    if (p.is_absolute()) return false;
    for (const auto& i : p) {
        if (i.empty() || i == ".") continue;
        if (i == ".." || i.native().find('\0') != std::string::npos) return false;
        components.push_back(i.native());
    }
    return true;
}

std::optional<std::filesystem::path> strip_prefix(const std::filesystem::path& path,
                                                   const std::filesystem::path& root) {
    if (root.empty()) return std::nullopt;
    auto i = path.begin();
    for (const auto& component : root) {
        if (i == path.end() || *i != component) return std::nullopt;
        ++i;
    }
    std::filesystem::path result;
    for (; i != path.end(); ++i) result /= *i;
    return result;
}

std::filesystem::path pinned_path(const std::filesystem::path& path) {
    if (path.empty()) return {};
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec);
    if (ec || absolute == absolute.root_path() ||
        std::filesystem::is_symlink(std::filesystem::symlink_status(absolute, ec)) || ec) return {};
    auto canonical = std::filesystem::canonical(absolute, ec);
    if (ec || canonical == canonical.root_path()) return {};
    return canonical;
}

struct Location { bool resource; std::vector<std::string> parts; int overlay = -1; bool shared = false; int mod = -1; };
struct Leaf { Fd parent; std::string name; };

int translate_open(Word a, int& out) {
    // AArch64 UAPI: O_DIRECTORY is 040000, O_NOFOLLOW is 0100000.
    constexpr Word mask = 3 | 0100 | 0200 | 01000 | 02000 | 04000 | 040000 |
                          0100000 | 0400000 | 02000000;
    if ((a & ~mask) || (a & 3) == 3) return EINVAL;
    out = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | static_cast<int>(a & 3);
    if (a & 0100) out |= O_CREAT;
    if (a & 0200) out |= O_EXCL;
    if (a & 01000) out |= O_TRUNC;
    if (a & 02000) out |= O_APPEND;
    if (a & 040000) out |= O_DIRECTORY;
    return 0;
}
} // namespace

struct GuestFiles::State {
    Guest* guest;
    Word errno_cell;
    Console console;
    std::filesystem::path state_path, resource_path, shared_path;
    Fd shared_fd;
    Fd state_fd, resource_fd;
    struct AssetOverlay { std::filesystem::path path; Fd root; bool merge_resources; };
    std::vector<AssetOverlay> overlays;
    struct ModMount { std::string id; std::filesystem::path package_path, writable_path; Fd package, writable; };
    std::vector<ModMount> mods;
    std::map<int, Fd> descriptors;
    struct Gzip { gzFile stream; int fd; };
    std::map<Word, Gzip> gzip;
    // Opaque guest cookies, never addresses of host zlib objects.
    Word next_gzip = 0x00007fff00000000;
    struct File { std::FILE* stream; int fd; };
    std::map<Word, File> streams;
    Word next_file = 0x00007fff01000000;

    static constexpr Word directory_scratch = 0x29A00000;
    static constexpr size_t directory_limit = 128, directory_stride = 512, record_size = 280;
    using Directory = std::unique_ptr<DIR, int(*)(DIR*)>;
    struct DirectoryStream { Directory stream; size_t scratch; };
    std::map<Word, DirectoryStream> directories;
    std::array<bool, directory_limit> directory_slot{};
    Word next_directory = 0x00007fff02000000;
    bool directory_memory_ready;

    State(Guest& g, Word e, std::filesystem::path s, std::filesystem::path r, Console output)
        : guest(&g), errno_cell(e), console(std::move(output)), state_path(pinned_path(s)), resource_path(pinned_path(r)),
          state_fd(state_path.empty() ? -1 : ::open(state_path.c_str(), dir_flags)),
          resource_fd(resource_path.empty() ? -1 : ::open(resource_path.c_str(), dir_flags)),
          directory_memory_ready(g.map_region(directory_scratch, directory_limit * directory_stride,
                                               {true, true, false})) {}

    ~State() {
        for (const auto& entry : gzip) ::gzclose(entry.second.stream);
        for (const auto& entry : streams) std::fclose(entry.second.stream);
    }

    bool fail(int error, int64_t value = -1) {
        const std::array<uint8_t, 4> le{{static_cast<uint8_t>(error), static_cast<uint8_t>(error >> 8), 0, 0}};
        return guest->write(guest->errno_address(errno_cell), le.data(), le.size()) && result(value);
    }
    bool result(int64_t value) { return guest->write_register(0, static_cast<Word>(value)); }

    int read_string(Word addr, std::string& str, size_t limit) {
        for (size_t i = 0; i < limit; ++i) {
            char c;
            if (addr > std::numeric_limits<Word>::max() - i || !guest->read(addr + i, &c, 1)) return EFAULT;
            if (!c) return 0;
            str += c;
        }
        return ENAMETOOLONG;
    }

    int read_path(Word addr, std::filesystem::path& path) {
        std::string str;
        if (const auto e = read_string(addr, str, path_limit)) return e;
        if (str.empty()) return ENOENT;
        path = str;
        return 0;
    }

    int locate(const std::filesystem::path& path, Location& loc) {
        constexpr const char* kiwi_roots[] = {
            "/sdcard/Android/data/net.kiwi.launcher/files",
            "/storage/emulated/0/Android/data/net.kiwi.launcher/files",
            "/data/user/0/net.kiwi.launcher/files",
            "/data/data/net.kiwi.launcher/files",
        };
        for (const auto* prefix : kiwi_roots) {
            const auto stripped = strip_prefix(path, prefix);
            if (!stripped) continue;
            if (!split(*stripped, loc.parts) || loc.parts.size()<2 || loc.parts[0]!="mods")
                return EACCES;
            const auto mod = std::find_if(mods.begin(),mods.end(),
                [&](const auto& mount){return mount.id==loc.parts[1];});
            if (mod==mods.end()) return EACCES;
            loc.mod=static_cast<int>(mod-mods.begin());
            loc.parts.erase(loc.parts.begin(),loc.parts.begin()+2);
            loc.resource=loc.parts.empty() || (loc.parts[0]!="data" && loc.parts[0]!="saves");
            return 0;
        }
        if (!path.is_absolute()) {
            loc.resource = false;
            if (!split(path, loc.parts)) return EACCES;
            if (!loc.parts.empty() && loc.parts[0] == "resources" &&
                std::any_of(overlays.begin(),overlays.end(),[](const auto& overlay) { return overlay.merge_resources; })) {
                loc.resource = true;
                loc.parts.erase(loc.parts.begin());
            }
        } else {
            std::optional<std::filesystem::path> stripped = strip_prefix(path, resource_path);
            loc.resource = stripped.has_value();
            if (!stripped) stripped = strip_prefix(path, state_path);
            if (!stripped) stripped = strip_prefix(path, "/data/user/0/com.touchfoo.swordigo");
            if (!stripped) stripped = strip_prefix(path, "/data/data/com.touchfoo.swordigo");
            if (!stripped || !split(*stripped, loc.parts)) return EACCES;
        }
        if (shared_fd && !loc.resource && loc.parts.size() >= 2 &&
            loc.parts[0] == "files" && loc.parts[1] == "Documents") {
            loc.shared = true;
            loc.parts.erase(loc.parts.begin(), loc.parts.begin() + 2);
        }
        return 0;
    }

    int parent_at(const Location& loc, Leaf& leaf) {
        const auto root = loc.mod>=0 ? (loc.resource ? mods[static_cast<size_t>(loc.mod)].package.get() :
                                                       mods[static_cast<size_t>(loc.mod)].writable.get()) :
                          loc.overlay >= 0 ? overlays[static_cast<size_t>(loc.overlay)].root.get() :
                          loc.resource ? resource_fd.get() : loc.shared ? shared_fd.get() : state_fd.get();
        if (root < 0) return ENOENT;
        Fd fd(::fcntl(root, F_DUPFD_CLOEXEC, 0));
        if (!fd) return errno;
        for (size_t i = 0; i + 1 < loc.parts.size(); ++i) {
            Fd child(::openat(fd.get(), loc.parts[i].c_str(), dir_flags));
            if (!child) return errno;
            fd = std::move(child);
        }
        leaf.parent = std::move(fd);
        leaf.name = loc.parts.empty() ? "." : loc.parts.back();
        return 0;
    }

    int parent(const Location& loc, Leaf& leaf) {
        if (loc.mod<0 && loc.resource && loc.overlay<0 && !loc.parts.empty()) {
            for (size_t i=0;i<overlays.size();++i) {
                if (!overlays[i].merge_resources) continue;
                Location layered=loc;
                layered.overlay=static_cast<int>(i);
                const int error=parent_at(layered,leaf);
                if (error==ENOENT) continue;
                if (error) return error;
                struct stat st{};
                if (::fstatat(leaf.parent.get(),leaf.name.c_str(),&st,AT_SYMLINK_NOFOLLOW)==0)
                    return (S_ISREG(st.st_mode)||S_ISDIR(st.st_mode)) ? 0 : EACCES;
                if (errno!=ENOENT) return errno;
            }
        }
        return parent_at(loc,leaf);
    }

    int open_file(const Location& loc, int flags, unsigned mode, int& guest_fd) {
        if (loc.resource && (flags & (O_ACCMODE | O_CREAT | O_TRUNC | O_APPEND))) return EROFS;
        if (descriptors.size() >= 256) return EMFILE;
        Leaf leaf;
        if (const int e = parent(loc, leaf)) return e;
        // Inspect a pinned inode before opening for I/O. The final path cannot
        // be swapped to a device or FIFO between validation and open/truncate.
        Fd inode(::openat(leaf.parent.get(), leaf.name.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
        Fd fd;
        if (inode) {
            if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) return EEXIST;
            struct stat st{};
            if (::fstat(inode.get(), &st) < 0) return errno;
            if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return EACCES;
            if (S_ISREG(st.st_mode) && st.st_nlink != 1 &&
                (loc.shared || loc.mod>=0 || (flags & (O_ACCMODE | O_TRUNC | O_APPEND)))) return EACCES;
            const auto pinned = "/proc/self/fd/" + std::to_string(inode.get());
            fd = Fd(::open(pinned.c_str(), flags & ~(O_NOFOLLOW | O_CREAT | O_EXCL)));
        } else {
            if (errno != ENOENT || !(flags & O_CREAT)) return errno;
            // O_EXCL prevents opening a different inode created after lookup.
            fd = Fd(::openat(leaf.parent.get(), leaf.name.c_str(), flags | O_EXCL, mode & 0700));
        }
        if (!fd) return errno;
        for (guest_fd = 3; descriptors.count(guest_fd); ++guest_fd) {}
        descriptors.emplace(guest_fd, std::move(fd));
        return 0;
    }

    int open_stream(Word a, Word b, File& out) {
        std::filesystem::path path;
        if (const int e = read_path(a, path)) return e;
        Location loc{};
        if (const int e = locate(path, loc)) return e;
        std::string mode;
        if (const int e = read_string(b, mode, 8)) return e;
        if (mode.empty() || std::string_view("rwa").find(mode.front()) == std::string_view::npos)
            return EINVAL;
        bool exclusive = false, update = false, binary = false, cloexec = false;
        for (size_t i = 1; i < mode.size(); ++i) {
            bool* flag = nullptr;
            switch (mode[i]) {
                case '+': flag = &update; break;
                case 'b': flag = &binary; break;
                case 'e': flag = &cloexec; break;
                case 'x': flag = &exclusive; break;
                default: return EINVAL;
            }
            if (*flag) return EINVAL;
            *flag = true;
        }
        if (exclusive && mode.front() != 'w') return EINVAL;
        const bool read = mode.front() == 'r';
        int flags = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
        flags |= update ? O_RDWR : (read ? O_RDONLY : O_WRONLY);
        if (!read) flags |= O_CREAT | (mode.front() == 'w' ? O_TRUNC : O_APPEND);
        if (exclusive) flags |= O_EXCL;
        int fd;
        if (const int e = open_file(loc, flags, 0600, fd)) return e;
        auto& owned = descriptors.at(fd);
        struct stat st{};
        if (::fstat(owned.get(), &st) < 0 || !S_ISREG(st.st_mode)) {
            const int e = S_ISDIR(st.st_mode) ? EISDIR : (st.st_mode ? EINVAL : errno);
            descriptors.erase(fd);
            return e;
        }
        const char host_mode[3] = {mode.front(), update ? '+' : '\0', '\0'};
        auto stream = ::fdopen(owned.get(), host_mode);
        if (!stream) {
            const int e = errno;
            descriptors.erase(fd);
            return e;
        }
        owned.release();
        out = {stream, fd};
        return 0;
    }

    int close_stream(std::map<Word, File>::iterator i) {
        const int status = std::fclose(i->second.stream);
        const int e = status == EOF ? errno : 0;
        descriptors.erase(i->second.fd);
        streams.erase(i);
        return e;
    }

    bool stdio_call(std::string_view name, Word a, Word b, Word c, Word d) {
        if (name == "fopen" || name == "fopen64" || name == "freopen") {
            const bool reopen = name == "freopen";
            if (reopen) {
                const auto prev = streams.find(c);
                if (prev == streams.end()) return fail(EBADF, 0);
                close_stream(prev);
            } else if (next_file >= 0x00007fff02000000) return fail(EMFILE, 0);
            const Word cookie = reopen ? c : next_file;
            const auto fresh = streams.emplace(cookie, File{nullptr, -1}).first;
            try {
                if (const int e = open_stream(a, b, fresh->second)) {
                    streams.erase(fresh);
                    return fail(e, 0);
                }
            } catch (...) {
                streams.erase(fresh);
                throw;
            }
            if (!reopen) next_file += 16;
            return result(static_cast<int64_t>(cookie));
        }

        if (name == "fflush" && !a) {
            int error = 0;
            if (console && (!console(false,{}) || !console(true,{}))) error=EIO;
            for (const auto& i : streams) if (std::fflush(i.second.stream) == EOF && !error) error = errno;
            for (auto* console : {stdout, stderr}) if (std::fflush(console) == EOF && !error) error = errno;
            return error ? fail(error) : result(0);
        }
        const bool read = name == "fread", write = name == "fwrite", line=name=="fgets";
        const Word cookie = read || write ? d : line ? c :
            (name == "fputs" || name == "fputc" || name == "putc" || name == "ungetc") ? b : a;
        const auto i = streams.find(cookie);
        std::FILE* stream = nullptr;
        if (i != streams.end()) {
            stream = i->second.stream;
        } else if (cookie == stdout_cookie || cookie == stderr_cookie) {
            if (!write && name != "fputs" && name != "fputc" && name != "putc" && name != "fflush")
                return fail(EBADF, read || line ? 0 : -1);
            stream = cookie == stdout_cookie ? stdout : stderr;
        } else if (cookie == stdin_cookie) {
            // The runner has no guest input channel. Never block on host stdin.
            return fail(ENOTSUP, read || write || line ? 0 : -1);
        } else {
            return fail(EBADF, read || write || line ? 0 : -1);
        }
        if (name == "fclose") {
            const int status = close_stream(i);
            return status ? fail(status) : result(0);
        }
        if (name == "fileno") return result(i->second.fd); // only tracked guest streams reach here
        const bool console_stream=i==streams.end() && bool(console);
        if (name == "fflush" && console_stream)
            return console(cookie==stderr_cookie,{}) ? result(0) : fail(EIO);
        if (name == "fflush") return std::fflush(stream) == EOF ? fail(errno) : result(0);
        if (name == "feof") return result(std::feof(stream));
        if (name == "ferror") return result(std::ferror(stream));
        if (name == "clearerr") { std::clearerr(stream); return result(0); }
        if (name == "rewind") { std::rewind(stream); return result(0); }
        if (name == "fseek" || name == "fseeko" || name == "fseeko64") {
            if (static_cast<uint32_t>(c) > SEEK_END) return fail(EINVAL);
            return ::fseeko(stream, static_cast<off_t>(b), static_cast<int>(c)) ? fail(errno) : result(0);
        }
        if (name == "ftell" || name == "ftello" || name == "ftello64") {
            const auto pos = ::ftello(stream);
            return pos < 0 ? fail(errno) : result(pos);
        }
        if (name == "ungetc") return result(std::ungetc(static_cast<int>(a), stream));
        if (name == "getc" || name == "fgetc") {
            const int value = std::fgetc(stream);
            return value == EOF && std::ferror(stream) ? fail(errno) : result(value);
        }
        if (name == "fputc" || name == "putc") {
            if (console_stream) {
                const char byte=static_cast<char>(a);
                return console(cookie==stderr_cookie,{&byte,1})
                    ? result(static_cast<unsigned char>(byte)) : fail(EIO);
            }
            const int value = std::fputc(static_cast<int>(a), stream);
            return value == EOF ? fail(errno) : result(value);
        }
        if (line) {
            const auto n=static_cast<std::int32_t>(b);
            if (n<=0 || static_cast<size_t>(n)>stream_transfer_limit) return fail(EINVAL,0);
            if (!a || !guest->can_write(a,n)) return fail(EFAULT,0);
            std::vector<std::uint8_t> bytes;
            bytes.reserve(n);
            while (bytes.size()+1<static_cast<size_t>(n)) {
                const int value=std::fgetc(stream);
                if (value==EOF) {
                    if (std::ferror(stream)) return fail(errno,0);
                    if (bytes.empty()) return result(0);
                    break;
                }
                bytes.push_back(static_cast<std::uint8_t>(value));
                if (value=='\n') break;
            }
            bytes.push_back(0);
            return guest->write(a,bytes.data(),bytes.size()) ? result(a) : fail(EFAULT,0);
        }
        if (name == "fputs") {
            std::string str;
            if (const int e = read_string(a, str, stream_transfer_limit)) return fail(e);
            if (console_stream)
                return str.empty() || console(cookie==stderr_cookie,str) ? result(0) : fail(EIO);
            const int value = std::fputs(str.c_str(), stream);
            return value == EOF ? fail(errno) : result(value);
        }
        if (!b || !c) return result(0);
        if (c > stream_transfer_limit / b) return fail(EINVAL, 0);
        const auto count = static_cast<size_t>(b * c);
        std::vector<uint8_t> bytes(count);
        if (write) {
            if (!guest->read(a, bytes.data(), count)) return fail(EFAULT, 0);
            if (console_stream)
                return console(cookie==stderr_cookie,{reinterpret_cast<const char*>(bytes.data()),count})
                    ? result(c) : fail(EIO,0);
            const auto put = std::fwrite(bytes.data(), 1, count, stream);
            return put != count && std::ferror(stream) ? fail(errno, put / b) : result(put / b);
        }
        if (!guest->can_write(a, count)) return fail(EFAULT, 0);
        const auto got = std::fread(bytes.data(), 1, count, stream);
        if (got && !guest->write(a, bytes.data(), got)) return fail(EFAULT, 0);
        return got != count && std::ferror(stream) ? fail(errno, got / b) : result(got / b);
    }

    bool gzip_call(std::string_view name, Word a, Word b, Word c) {
        if (name == "gzdopen") {
            const auto fd = descriptors.find(static_cast<int>(a));
            if (fd == descriptors.end() || !fd->second) return fail(EBADF, 0);
            std::filesystem::path path;
            if (const int e = read_path(b, path)) return fail(e, 0);
            const auto& mode = path.native();
            if (mode.size() > 8 || mode.empty() || std::string_view("rwa").find(mode.front()) == std::string_view::npos ||
                mode.find_first_not_of("0123456789bfhRFTex", 1) != std::string::npos)
                return fail(EINVAL, 0);
            const int flags = ::fcntl(fd->second.get(), F_GETFL);
            if (flags < 0) return fail(errno, 0);
            if ((mode.front() == 'r' && (flags & O_ACCMODE) == O_WRONLY) ||
                (mode.front() != 'r' && (flags & O_ACCMODE) == O_RDONLY))
                return fail(EBADF, 0);
            struct stat st{};
            if (::fstat(fd->second.get(), &st) < 0) return fail(errno, 0);
            if (!S_ISREG(st.st_mode)) return fail(EINVAL, 0);
            if (next_gzip >= 0x00007fff01000000) return fail(EMFILE, 0);
            const auto cookie = next_gzip;
            // Reserve the map slot before transferring ownership to zlib.
            const auto entry = gzip.emplace(cookie, Gzip{nullptr, fd->first}).first;
            auto stream = ::gzdopen(fd->second.get(), mode.c_str());
            if (!stream) { gzip.erase(entry); return result(0); }
            fd->second.release();
            entry->second.stream = stream;
            next_gzip += 16;
            return result(static_cast<int64_t>(cookie));
        }

        const auto entry = gzip.find(a);
        if (entry == gzip.end()) return result(name == "gzclose" ? Z_STREAM_ERROR : (name == "gzwrite" ? 0 : -1));
        const auto stream = entry->second.stream;
        if (name == "gzclose") {
            const auto fd = entry->second.fd;
            const auto status = ::gzclose(stream);
            gzip.erase(entry);
            descriptors.erase(fd);
            return result(status);
        }

        const bool write = name == "gzwrite";
        // zlib uses an unsigned int size but an int result. Keep one guest
        // request bounded and avoid advancing the stream for invalid buffers.
        const auto len = static_cast<uint32_t>(c);
        if (len > 16 * transfer_limit) return fail(EINVAL, write ? 0 : -1);
        if (!len) return result(0);
        std::vector<uint8_t> bytes(len);
        if (write) {
            if (!guest->read(b, bytes.data(), len)) return fail(EFAULT, 0);
            return result(::gzwrite(stream, bytes.data(), len));
        }
        if (!guest->can_write(b, len)) return fail(EFAULT);
        const int count = ::gzread(stream, bytes.data(), len);
        if (count > 0 && !guest->write(b, bytes.data(), static_cast<size_t>(count))) return fail(EFAULT);
        return result(count);
    }

    bool directory_call(std::string_view name, Word a) {
        if (name == "opendir") {
            if (!directory_memory_ready) return fail(ENOMEM, 0);
            std::filesystem::path path;
            if (const int e = read_path(a, path)) return fail(e, 0);
            Location loc{};
            if (const int e = locate(path, loc)) return fail(e, 0);
            Leaf leaf;
            if (const int e = parent(loc, leaf)) return fail(e, 0);
            const auto free = std::find(directory_slot.begin(), directory_slot.end(), false);
            if (free == directory_slot.end()) return fail(EMFILE, 0);
            Fd fd(::openat(leaf.parent.get(), leaf.name.c_str(), dir_flags));
            if (!fd) return fail(errno, 0);
            Directory dir(::fdopendir(fd.get()), &::closedir);
            if (!dir) return fail(errno, 0);
            fd.release();
            const auto slot = static_cast<size_t>(free - directory_slot.begin());
            const auto token = next_directory;
            directories.emplace(token, DirectoryStream{std::move(dir), slot});
            *free = true;
            next_directory += 16;
            return result(token);
        }
        const auto it = directories.find(a);
        if (it == directories.end()) return fail(EBADF, name == "closedir" ? -1 : 0);
        if (name == "closedir") {
            auto* dir = it->second.stream.release();
            directory_slot[it->second.scratch] = false;
            directories.erase(it);
            return ::closedir(dir) < 0 ? fail(errno) : result(0);
        }

        errno = 0;
        const auto* item = ::readdir(it->second.stream.get());
        if (!item) return errno ? fail(errno, 0) : result(0);
        // Bionic AArch64 dirent/dirent64: ino64, off64, unsigned short,
        // unsigned char, char[256], and tail padding to 8-byte alignment.
        std::array<uint8_t, record_size> record{};
        const auto count = std::char_traits<char>::length(item->d_name);
        if (count >= 256) return fail(EOVERFLOW, 0);
        put<uint64_t>(record, 0, item->d_ino);
        put<int64_t>(record, 8, item->d_off);
        put<uint16_t>(record, 16, static_cast<uint16_t>((19 + count + 1 + 7) & ~size_t{7}));
        record[18] = item->d_type;
        std::copy_n(item->d_name, count, record.begin() + 19);
        const Word address = directory_scratch + it->second.scratch * directory_stride;
        return guest->write(address, record.data(), record.size()) ? result(address) : fail(EFAULT, 0);
    }

    bool execute(std::string_view name, Guest& g) {
        if (&g != guest) return false;
        const Word a = g.read_register(0), b = g.read_register(1), c = g.read_register(2);
        if (name == "opendir" || name == "readdir" || name == "readdir64" || name == "closedir")
            return directory_call(name, a);
        if (name == "gzdopen" || name == "gzclose" || name == "gzread" || name == "gzwrite")
            return gzip_call(name, a, b, c);
        if (is_stdio(name)) return stdio_call(name, a, b, c, g.read_register(3));
        if (name=="fsync" || name=="fdatasync") {
            const auto entry=descriptors.find(static_cast<int>(a));
            if (entry==descriptors.end()) return fail(EBADF);
            int host=entry->second.get();
            if (host<0) {
                const auto stream=std::find_if(streams.begin(),streams.end(),[&](const auto& item) {
                    return item.second.fd==entry->first;
                });
                if (stream==streams.end()) return fail(EBADF);
                host=::fileno(stream->second.stream);
            }
            if (host<0) return fail(EBADF);
            const int status=name=="fsync"? ::fsync(host) : ::fdatasync(host);
            return status<0?fail(errno):result(0);
        }
        if (name == "read" || name == "write" || name == "close" || name == "lseek" ||
            name == "lseek64" || name == "fstat" || name == "fstat64") {
            if (name=="write" && console && (a==1 || a==2)) {
                if (!c) return result(0);
                const auto count=static_cast<std::size_t>(std::min<Word>(transfer_limit,c));
                std::string bytes(count,'\0');
                if (!g.read(b,bytes.data(),count)) return fail(EFAULT);
                return console(a==2,bytes) ? result(count) : fail(EIO);
            }
            const auto fd = descriptors.find(static_cast<int>(a));
            if (fd == descriptors.end() || !fd->second) return fail(EBADF);
            if (name == "close") { descriptors.erase(fd); return result(0); }
            if (name == "lseek" || name == "lseek64") {
                if (static_cast<uint32_t>(c) > SEEK_END) return fail(EINVAL);
                const auto r = ::lseek(fd->second.get(), static_cast<off_t>(b), static_cast<int>(c));
                return r < 0 ? fail(errno) : result(r);
            }
            if (name == "fstat" || name == "fstat64") {
                struct stat st{};
                if (::fstat(fd->second.get(), &st) < 0) return fail(errno);
                const auto bytes = encode_stat(st);
                return g.write(b, bytes.data(), bytes.size()) ? result(0) : fail(EFAULT);
            }
            if (!c) return result(0);
            const auto count = static_cast<size_t>(std::min<Word>(transfer_limit, c));
            std::vector<uint8_t> buffer(count);
            if (name == "write") {
                if (!g.read(b, buffer.data(), count)) return fail(EFAULT);
                const auto r = ::write(fd->second.get(), buffer.data(), count);
                return r < 0 ? fail(errno) : result(r);
            }
            if (!g.can_write(b, count)) return fail(EFAULT);
            const auto r = ::read(fd->second.get(), buffer.data(), count);
            if (r < 0) return fail(errno);
            return (!r || g.write(b, buffer.data(), static_cast<size_t>(r))) ? result(r) : fail(EFAULT);
        }

        std::filesystem::path path;
        if (const int e = read_path(a, path)) return fail(e);
        Location loc{};
        if (const int e = locate(path, loc)) return fail(e);
        if (name == "open" || name == "open64" || name == "__open_2") {
            int flags;
            if (const int e = translate_open(static_cast<uint32_t>(b), flags)) return fail(e);
            if (name == "__open_2" && (flags & O_CREAT)) return fail(EINVAL);
            int guest_fd;
            if (const int e = open_file(loc, flags, static_cast<unsigned>(c), guest_fd)) return fail(e);
            return result(guest_fd);
        }
        Leaf leaf;
        if (const int e = parent(loc, leaf)) return fail(e);
        if (name=="access" || name=="chmod") {
            if (name=="access" && (b & ~Word{R_OK|W_OK|X_OK})) return fail(EINVAL);
            if (loc.resource && (name=="chmod" || (b&W_OK))) return fail(EROFS);
            if (name=="chmod" && (loc.parts.empty() || (loc.mod>=0 && loc.parts.size()==1))) return fail(EBUSY);
            Fd inode(::openat(leaf.parent.get(),leaf.name.c_str(),O_PATH|O_NOFOLLOW|O_CLOEXEC));
            if (!inode) return fail(errno);
            struct stat st{};
            if (::fstat(inode.get(),&st)<0) return fail(errno);
            if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return fail(EACCES);
            const auto pinned="/proc/self/fd/"+std::to_string(inode.get());
            if (name=="access") return ::access(pinned.c_str(),static_cast<int>(b))<0 ? fail(errno) : result(0);
            if (S_ISREG(st.st_mode) && st.st_nlink!=1) return fail(EACCES);
            Fd file(::open(pinned.c_str(),O_RDONLY|O_NONBLOCK|O_CLOEXEC));
            if (!file) return fail(errno);
            return ::fchmod(file.get(),static_cast<mode_t>(b&0700))<0 ? fail(errno) : result(0);
        }
        if (name == "rename" || name == "remove") {
            if (loc.resource) return fail(EROFS);
            if (loc.parts.empty() || (loc.mod>=0 && loc.parts.size()==1) || (shared_fd && !loc.shared && loc.parts.size() == 1 && loc.parts[0] == "files")) return fail(EBUSY);
            struct stat source{};
            if (::fstatat(leaf.parent.get(), leaf.name.c_str(), &source, AT_SYMLINK_NOFOLLOW) < 0)
                return fail(errno);
            if (!S_ISREG(source.st_mode) && !S_ISDIR(source.st_mode)) return fail(EACCES);
            if (name == "remove") {
                // Like Bionic remove(): unlink files or remove an empty directory.
                // Neither mode follows the final component.
                const int flags = S_ISDIR(source.st_mode) ? AT_REMOVEDIR : 0;
                return ::unlinkat(leaf.parent.get(), leaf.name.c_str(), flags) < 0 ? fail(errno) : result(0);
            }
            std::filesystem::path destination;
            if (const int e = read_path(b, destination)) return fail(e);
            Location dest{};
            if (const int e = locate(destination, dest)) return fail(e);
            if (dest.resource) return fail(EROFS);
            if (dest.parts.empty() || (dest.mod>=0 && dest.parts.size()==1) || (shared_fd && !dest.shared && dest.parts.size() == 1 && dest.parts[0] == "files")) return fail(EBUSY);
            if (loc.mod != dest.mod || (loc.mod>=0 && loc.parts.front()!=dest.parts.front())) return fail(EXDEV);
            if (loc.shared != dest.shared) {
                // Stock SaveByteBufferToFile stages save/options files in
                // private cache, then renames the identical basename into
                // Documents. Permit only this one-way, regular-file transfer.
                const auto ext = std::filesystem::path(leaf.name).extension();
                const bool stock_save = ext == ".gplayer" || leaf.name == "options.gopt";
                if (loc.shared || !dest.shared || loc.parts.size() != 2 ||
                    loc.parts[0] != "cache" || dest.parts.size() != 1 ||
                    dest.parts[0] != leaf.name || !stock_save ||
                    !S_ISREG(source.st_mode) || source.st_nlink != 1)
                    return fail(EXDEV);
            }
            Leaf dest_leaf;
            if (const int e = parent(dest, dest_leaf)) return fail(e);
            struct stat existing{};
            if (::fstatat(dest_leaf.parent.get(), dest_leaf.name.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
                if (!S_ISREG(existing.st_mode) && !S_ISDIR(existing.st_mode)) return fail(EACCES);
            } else if (errno != ENOENT) return fail(errno);
            // Kernel atomic replacement within the pinned state directory. Open
            // guest streams retain their original inode until explicitly closed.
            return ::renameat(leaf.parent.get(), leaf.name.c_str(), dest_leaf.parent.get(), dest_leaf.name.c_str()) < 0
                ? fail(errno) : result(0);
        }
        if (name == "mkdir") {
            if (loc.resource) return fail(EROFS);
            return ::mkdirat(leaf.parent.get(), leaf.name.c_str(), static_cast<unsigned>(b) & 0700) < 0
                ? fail(errno) : result(0);
        }
        struct stat st{};
        if (::fstatat(leaf.parent.get(), leaf.name.c_str(), &st, AT_SYMLINK_NOFOLLOW) < 0) return fail(errno);
        if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return fail(EACCES);
        const auto bytes = encode_stat(st);
        return g.write(b, bytes.data(), bytes.size()) ? result(0) : fail(EFAULT);
    }
};

GuestFiles::GuestFiles(Guest& guest, Word errno_cell, std::filesystem::path state,
                       std::filesystem::path resource_root, Console console)
    : state_(std::make_shared<State>(guest, errno_cell, std::move(state), std::move(resource_root), std::move(console))) {}

std::optional<Guest::Import> GuestFiles::dispatch(std::string_view name) const {
    constexpr std::string_view names[] = {"stat", "stat64", "access", "chmod", "mkdir", "rename", "remove", "open", "open64", "__open_2",
                                          "close", "read", "write", "lseek", "lseek64", "fstat", "fstat64", "fsync", "fdatasync",
                                          "gzdopen", "gzclose", "gzread", "gzwrite",
                                          "opendir", "readdir", "readdir64", "closedir"};
    if (std::find(std::begin(names), std::end(names), name) == std::end(names) && !is_stdio(name))
        return std::nullopt;
    return Guest::Import([s = state_, name = std::string(name)](Guest& g) { return s->execute(name, g); });
}

bool GuestFiles::mount_kiwi_mod(std::string_view id, const std::filesystem::path& package,
                                 const std::filesystem::path& writable) {
    if (id.empty() || id.size()>128 || id=="." || id==".." || state_->mods.size()>=max_kiwi_mods ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
            !=std::string_view::npos) return false;
    const auto overlap=[](const auto& a,const auto& b) {
        return strip_prefix(a,b) || strip_prefix(b,a);
    };
    auto pp=pinned_path(package), wp=pinned_path(writable);
    const auto distinct=[&](const auto& root) {
        if (root.empty() || overlap(root,state_->state_path) || overlap(root,state_->resource_path) ||
            overlap(root,state_->shared_path)) return false;

        for (const auto& m : state_->mods)
            if (m.id==id || overlap(root,m.package_path) || overlap(root,m.writable_path)) return false;
        return true;
    };
    if (!distinct(pp) || !distinct(wp) || overlap(pp,wp)) return false;
    for (const auto& o : state_->overlays) if (overlap(wp,o.path)) return false;
    auto pin=[](const auto& input,const auto& canonical) {
        std::error_code ec;
        const auto p=std::filesystem::absolute(input,ec).lexically_normal();
        if (ec || p!=canonical) return Fd{};
        Fd root(::open("/",dir_flags));
        for (const auto& part : p.relative_path()) {
            if (!root) break;
            Fd next(::openat(root.get(),part.c_str(),dir_flags));
            root=std::move(next);
        }
        return root;
    };
    auto pr=pin(package,pp), wr=pin(writable,wp);
    if (!pr || !wr) return false;
    state_->mods.push_back({std::string(id),std::move(pp),std::move(wp),std::move(pr),std::move(wr)});
    return true;
}

bool GuestFiles::use_shared_documents(const std::filesystem::path& path) {
    const auto pinned = pinned_path(path);
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec).lexically_normal();
    const auto overlaps = [&](const auto& other) {
        return strip_prefix(pinned, other) || strip_prefix(other, pinned);
    };
    if (ec || pinned.empty() || absolute != pinned || overlaps(state_->state_path) ||
        overlaps(state_->resource_path)) return false;
    for (const auto& overlay : state_->overlays) if (overlaps(overlay.path)) return false;
    for (const auto& m : state_->mods) if (overlaps(m.package_path) || overlaps(m.writable_path)) return false;
    if (state_->shared_fd) return pinned == state_->shared_path;
    Fd root(::open("/", dir_flags));
    if (!root) return false;
    for (const auto& part : absolute.relative_path()) {
        Fd next(::openat(root.get(), part.c_str(), dir_flags));
        if (!next) return false;
        root = std::move(next);
    }
    state_->shared_path = pinned;
    state_->shared_fd = std::move(root);
    return true;
}

bool GuestFiles::allow_asset_overlay(const std::filesystem::path& path, std::size_t limit, bool merge_resources) {
    auto pinned = pinned_path(path);
    if (pinned.empty() || strip_prefix(pinned, state_->state_path) ||
        strip_prefix(state_->state_path, pinned) ||
        strip_prefix(pinned, state_->shared_path) ||
        (!state_->shared_path.empty() && strip_prefix(state_->shared_path, pinned))) return false;
    for (const auto& m : state_->mods)
        if (strip_prefix(pinned,m.writable_path) || strip_prefix(m.writable_path,pinned)) return false;
    if (pinned == state_->resource_path) return bool(state_->resource_fd);
    for (auto& overlay : state_->overlays) {
        if (pinned == overlay.path) {
            overlay.merge_resources |= merge_resources;
            return true;
        }
    }
    if (state_->overlays.size() >= limit) return false;
    Fd root(::open(pinned.c_str(), dir_flags));
    if (!root) return false;
    state_->overlays.push_back({std::move(pinned), std::move(root), merge_resources});
    return true;
}

std::optional<int> GuestFiles::open_asset_fd(const std::filesystem::path& path) {
    if (!path.is_absolute()) return std::nullopt;
    std::optional<std::filesystem::path> rel = strip_prefix(path, state_->resource_path);
    Location loc{true, {}};
    // Prefer the most specific independently approved/pinned root if paths
    // overlap. Do not fall back to another root when the selected open fails.
    auto base = state_->resource_path.native().size();
    if (!rel) base = 0;
    for (size_t i = 0; i < state_->overlays.size(); ++i) {
        const auto& overlay = state_->overlays[i];
        if (overlay.path.native().size() <= base) continue;
        if (auto match = strip_prefix(path, overlay.path)) {
            base = overlay.path.native().size();
            rel = std::move(match);
            loc.overlay = static_cast<int>(i);
        }
    }
    if (!rel || !split(*rel, loc.parts) || loc.parts.empty()) return std::nullopt;
    int fd;
    if (state_->open_file(loc, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0, fd)) return std::nullopt;
    if (struct stat st{}; ::fstat(state_->descriptors.at(fd).get(), &st) < 0 || !S_ISREG(st.st_mode)) {
        state_->descriptors.erase(fd);
        return std::nullopt;
    }
    return fd;
}

} // namespace swordfare::platform
