#include "swordfare/platform/guest_files.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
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
constexpr size_t transfer_limit = 1024 * 1024;
constexpr int dir_flags = O_CLOEXEC | O_NOFOLLOW | O_DIRECTORY;

// Android Bionic ARM64 struct stat. Encode explicitly, never copy host stat.
template <typename T>
void put(std::array<uint8_t, 128>& b, size_t off, T value) {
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

struct Location { bool resource; std::vector<std::string> parts; };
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
    std::filesystem::path state_path, resource_path;
    Fd state_fd, resource_fd;
    std::map<int, Fd> descriptors;
    struct Gzip { gzFile stream; int fd; };
    std::map<Word, Gzip> gzip;
    // Opaque guest cookies, never addresses of host zlib objects.
    Word next_gzip = 0x00007fff00000000;

    State(Guest& g, Word e, std::filesystem::path s, std::filesystem::path r)
        : guest(&g), errno_cell(e), state_path(pinned_path(s)), resource_path(pinned_path(r)),
          state_fd(state_path.empty() ? -1 : ::open(state_path.c_str(), dir_flags)),
          resource_fd(resource_path.empty() ? -1 : ::open(resource_path.c_str(), dir_flags)) {}

    ~State() {
        for (const auto& entry : gzip) ::gzclose(entry.second.stream);
    }

    bool fail(int error, int64_t value = -1) {
        const std::array<uint8_t, 4> le{{static_cast<uint8_t>(error), static_cast<uint8_t>(error >> 8), 0, 0}};
        return guest->write(errno_cell, le.data(), le.size()) && result(value);
    }
    bool result(int64_t value) { return guest->write_register(0, static_cast<Word>(value)); }

    int read_path(Word addr, std::filesystem::path& path) {
        std::string str;
        for (size_t i = 0; i < path_limit; ++i) {
            char c;
            if (addr > std::numeric_limits<Word>::max() - i || !guest->read(addr + i, &c, 1)) return EFAULT;
            if (!c) {
                if (str.empty()) return ENOENT;
                path = str;
                return 0;
            }
            str += c;
        }
        return ENAMETOOLONG;
    }

    int locate(const std::filesystem::path& path, Location& loc) {
        if (!path.is_absolute()) {
            loc.resource = false;
            if (!split(path, loc.parts)) return EACCES;
        } else {
            std::optional<std::filesystem::path> stripped = strip_prefix(path, resource_path);
            loc.resource = stripped.has_value();
            if (!stripped) stripped = strip_prefix(path, state_path);
            if (!stripped) stripped = strip_prefix(path, "/data/user/0/com.touchfoo.swordigo");
            if (!stripped) stripped = strip_prefix(path, "/data/data/com.touchfoo.swordigo");
            if (!stripped || !split(*stripped, loc.parts)) return EACCES;
        }
        return 0;
    }

    int parent(const Location& loc, Leaf& leaf) {
        const auto root = loc.resource ? resource_fd.get() : state_fd.get();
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
                (flags & (O_ACCMODE | O_TRUNC | O_APPEND))) return EACCES;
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

    bool execute(std::string_view name, Guest& g) {
        if (&g != guest) return false;
        const Word a = g.read_register(0), b = g.read_register(1), c = g.read_register(2);
        if (name == "gzdopen" || name == "gzclose" || name == "gzread" || name == "gzwrite")
            return gzip_call(name, a, b, c);
        if (name == "read" || name == "write" || name == "close" || name == "lseek" ||
            name == "lseek64" || name == "fstat" || name == "fstat64") {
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
                       std::filesystem::path resource_root)
    : state_(std::make_shared<State>(guest, errno_cell, std::move(state), std::move(resource_root))) {}

std::optional<Guest::Import> GuestFiles::dispatch(std::string_view name) const {
    constexpr std::string_view names[] = {"stat", "stat64", "mkdir", "open", "open64", "__open_2",
                                          "close", "read", "write", "lseek", "lseek64", "fstat", "fstat64",
                                          "gzdopen", "gzclose", "gzread", "gzwrite"};
    if (std::find(std::begin(names), std::end(names), name) == std::end(names)) return std::nullopt;
    return Guest::Import([s = state_, name = std::string(name)](Guest& g) { return s->execute(name, g); });
}

std::optional<int> GuestFiles::open_asset_fd(const std::filesystem::path& path) {
    const auto rel = strip_prefix(path, state_->resource_path);
    Location loc{true, {}};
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
