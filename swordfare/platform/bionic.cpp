#include "swordfare/platform/bionic.h"
#include "swordfare/cpu/guest_machine.h"

#include <algorithm>
#include <array>
#include <limits>
#include <iterator>
#include <map>
#include <set>
#include <string>

namespace swordfare::platform {
namespace {
using Word = std::uint64_t;
using Machine = cpu::GuestMachine;
constexpr Word kScanLimit = 16 * 1024 * 1024;
constexpr std::size_t kChunk = 4096;
constexpr Word kMax = std::numeric_limits<Word>::max();
constexpr std::uint32_t kNoMemory = 12; // Linux/Android UAPI ENOMEM.
constexpr std::uint32_t kInvalid = 22; // Linux/Android UAPI EINVAL.

bool valid_range(Word start, Word n) { return n == 0 || n - 1 <= kMax - start; }
bool power_of_two(Word value) { return value != 0 && !(value & (value - 1)); }

// Use Android-style small allocation classes for naturally aligned guest
// objects. Reserving only the requested byte count leaves a different
// physical object stride from Bionic's jemalloc-style 64-bit heap. Keep
// the existing exact-size policy above this deliberately bounded range.
constexpr Word small_allocation_capacity(Word bytes) {
    if (bytes<=128) return (bytes+15)&~Word{15};
    if (bytes<=256) return (bytes+31)&~Word{31};
    if (bytes<=512) return (bytes+63)&~Word{63};
    return bytes;
}

template <std::size_t N> bool write_le(Machine& m, Word address, Word value) {
    std::array<std::uint8_t, N> bytes{};
    for (std::size_t i = 0; i < N; ++i) bytes[i] = static_cast<std::uint8_t>(value >> (8 * i));
    return m.write(address, bytes.data(), N);
}

bool transfer(Machine& m, Word dst, Word src, Word bytes) {
    if (!valid_range(dst, bytes) || !valid_range(src, bytes)) return false;
    std::array<std::uint8_t, kChunk> chunk{};
    const bool backward = dst > src && dst - src < bytes;
    for (Word done = 0; done < bytes;) {
        const auto size = static_cast<std::size_t>(std::min<Word>(kChunk, bytes - done));
        const Word off = backward ? bytes - done - size : done;
        if (!m.read(src + off, chunk.data(), size) || !m.write(dst + off, chunk.data(), size)) return false;
        done += size;
    }
    return true;
}

bool fill(Machine& m, Word dst, std::uint8_t byte, Word bytes) {
    if (!valid_range(dst, bytes)) return false;
    std::array<std::uint8_t, kChunk> chunk{};
    chunk.fill(byte);
    for (Word done = 0; done < bytes;) {
        const auto size = static_cast<std::size_t>(std::min<Word>(kChunk, bytes - done));
        if (!m.write(dst + done, chunk.data(), size)) return false;
        done += size;
    }
    return true;
}

// Return C string length (up to an optional bound), never a host pointer.
bool string_size(Machine& m, Word start, Word limit, Word& len) {
    const Word bound = std::min(limit, kScanLimit);
    for (len = 0; len < bound; ++len) {
        std::uint8_t byte;
        if (len > kMax - start || !m.read(start + len, &byte, 1)) return false;
        if (!byte) return true;
    }
    return len == limit;
}
} // namespace

struct Bionic::State {
    Word base, current, end;
    std::map<Word, Word> blocks, free_ranges;
    // Addresses give logarithmic coalescing. The second index stores usable
    // bytes after natural alignment so tiny padding holes are never scanned
    // on an ordinary malloc. Explicit over-/under-alignment is infrequent.
    std::set<std::pair<Word, Word>> natural_fit;
    static constexpr Word natural_alignment = 16;
    static Word usable(Word address, Word bytes) {
        const Word gap=(Word{0}-address)&(natural_alignment-1);
        return gap < bytes ? bytes-gap : 0;
    }
    void insert_free(Word address, Word bytes) {
        free_ranges.emplace(address,bytes);
        if (const Word size=usable(address,bytes)) natural_fit.emplace(size,address);
    }
    void erase_free(std::map<Word, Word>::iterator it) {
        if (const Word size=usable(it->first,it->second)) natural_fit.erase({size,it->first});
        free_ranges.erase(it);
    }
    Word take_free(std::map<Word, Word>::iterator it, Word bytes, Word alignment) {
        const Word start=it->first, size=it->second;
        const Word gap=(Word{0}-start)&(alignment-1);
        if (gap>size || bytes>size-gap) return 0;
        const Word aligned=start+gap;
        erase_free(it);
        if (gap) insert_free(start,gap);
        if (size-gap>bytes) insert_free(aligned+bytes,size-gap-bytes);
        blocks.emplace(aligned,bytes);
        return aligned;
    }

    State(Word address, std::size_t length)
        : base(address), current(address), end(address) {
        if ((address & 15) || length < 32 || length > kMax - address) return;
        current += 16;
        end += length;
    }

    bool initialized() const { return current > base; }

    Word allocate(Word bytes, Word alignment = 16) {
        if (!initialized() || !power_of_two(alignment)) return 0;
        bytes = std::max<Word>(1, bytes);
        if (alignment==natural_alignment) {
            bytes=small_allocation_capacity(bytes);
            const auto fit=natural_fit.lower_bound({bytes,0});
            if (fit!=natural_fit.end()) return take_free(free_ranges.find(fit->second),bytes,alignment);
        } else {
            // These calls are exceptional; retain exact POSIX alignment
            // semantics without introducing a size-index per alignment.
            for (auto it=free_ranges.begin(); it!=free_ranges.end(); ++it) {
                if (const Word address=take_free(it,bytes,alignment)) return address;
            }
        }
        if (current > kMax - (alignment - 1)) return 0;
        const Word next = (current + alignment - 1) & ~(alignment - 1);
        if (next > end || bytes > end - next) return 0;
        if (next != current) insert_free(current, next - current);
        current = next + bytes;
        blocks.emplace(next, bytes);
        return next;
    }

    bool release(Word address) {
        if (!address) return true;
        const auto block = blocks.find(address);
        if (block == blocks.end()) return false;
        Word start = address, bytes = block->second;
        auto next = free_ranges.lower_bound(start);
        if (next != free_ranges.begin()) {
            auto prev = std::prev(next);
            if (prev->first + prev->second == start) {
                start = prev->first;
                bytes += prev->second;
                erase_free(prev);
            }
        }
        if (next != free_ranges.end() && start + bytes == next->first) {
            bytes += next->second;
            erase_free(next);
        }
        // Reclaim the free suffix together with the never-allocated tail.
        if (start+bytes==current) current=start;
        else insert_free(start, bytes);
        blocks.erase(block);
        return true;
    }

    bool run(std::string_view name, Machine& m) {
        const Word a = m.read_register(0), b = m.read_register(1), c = m.read_register(2);
        const Word d = m.read_register(3);
        auto result = [&](Word value) { return m.write_register(0, value); };
        auto errno_result = [&](std::uint32_t err) {
            return write_le<4>(m, m.errno_address(base), err) && result(0);
        };
        if (name == "__errno") return result(m.errno_address(base));
        if (name == "malloc" || name == "calloc" || name == "memalign" ||
            name == "aligned_alloc" || name == "posix_memalign") {
            const bool calloc = name == "calloc";
            const bool posix = name == "posix_memalign";
            const bool aligned = name == "memalign" || name == "aligned_alloc";
            if (calloc && b && a > kMax / b) return errno_result(kNoMemory);
            if ((posix && (b < 8 || !power_of_two(b))) ||
                (aligned && (!power_of_two(a) || (name == "aligned_alloc" && b % a))))
                return posix ? result(kInvalid) : errno_result(kInvalid);
            const Word alignment = posix ? b : aligned ? std::max<Word>(16, a) : 16;
            const Word size = calloc ? a * b : posix ? c : aligned ? b : a;
            const Word addr = allocate(size, alignment);
            if (!addr) return posix ? result(kNoMemory) : errno_result(kNoMemory);
            if (calloc && !fill(m, addr, 0, blocks.at(addr))) { release(addr); return false; }
            if (!posix) return result(addr);
            if (!write_le<8>(m, a, addr)) { release(addr); return false; }
            return result(0);
        }
        if (name == "free") return release(a);
        if (name == "malloc_usable_size") {
            if (!a) return result(0);
            auto i = blocks.find(a);
            return i != blocks.end() && result(i->second);
        }
        if (name == "realloc") {
            if (!a) {
                const Word addr = allocate(b);
                return addr ? result(addr) : errno_result(kNoMemory);
            }
            if (!b) return release(a) && result(0);
            const auto i = blocks.find(a);
            if (i == blocks.end()) return false;
            const Word old_size = i->second;
            const Word addr = allocate(b);
            if (!addr) return errno_result(kNoMemory);
            if (!transfer(m, addr, a, std::min(old_size, b))) { release(addr); return false; }
            return release(a) && result(addr);
        }
        if (name == "memcpy" || name == "memmove" || name == "__memcpy_chk")
            return (name != "__memcpy_chk" || c <= d) && transfer(m, a, b, c) && result(a);
        if (name == "memset") return fill(m, a, static_cast<std::uint8_t>(b), c) && result(a);
        if (name == "strlen" || name == "strnlen" || name == "__strlen_chk") {
            Word bytes;
            return string_size(m, a, name == "strlen" ? kMax : b, bytes) &&
                   (name != "__strlen_chk" || bytes < b) && result(bytes);
        }
        if (name == "strcpy" || name == "strcat" || name == "strncpy" ||
            name == "__strncpy_chk" || name == "__strncpy_chk2" || name == "strncat") {
            const bool checked_source=name=="__strncpy_chk2";
            const bool pad = name == "strncpy" || name == "__strncpy_chk" || checked_source;
            const bool append = name == "strcat" || name == "strncat";
            const bool bounded = pad || name == "strncat";
            if ((name=="__strncpy_chk" || checked_source) && c>d) return false;
            if (pad && !c) return result(a);
            Word size, prefix = 0;
            if (append && !string_size(m, a, kMax, prefix)) return false;
            const Word source_limit=checked_source ? std::min(c,m.read_register(4)) : bounded ? c : kMax;
            if (!string_size(m,b,source_limit,size) || (checked_source && size==source_limit && source_limit<c) ||
                prefix > kMax - a || size > kMax - a - prefix) return false;
            const Word dst = a + prefix;
            if (pad && !valid_range(dst, c)) return false;
            if (!transfer(m, dst, b, size)) return false;
            if (pad) return fill(m, dst + size, 0, c - size) && result(a);
            return write_le<1>(m, dst + size, 0) && result(a);
        }
        if (name == "strstr" || name == "strcspn" || name == "strpbrk") {
            Word left_length, right_length;
            if (!string_size(m, a, kMax, left_length) || !string_size(m, b, kMax, right_length))
                return false;
            std::string left(static_cast<std::size_t>(left_length), '\0');
            std::string right(static_cast<std::size_t>(right_length), '\0');
            if ((!left.empty() && !m.read(a, left.data(), left.size())) ||
                (!right.empty() && !m.read(b, right.data(), right.size()))) return false;
            const auto match = name == "strstr" ? left.find(right) : left.find_first_of(right);
            if (name == "strcspn") return result(match == std::string::npos ? left.size() : match);
            return result(match == std::string::npos ? 0 : a + match);
        }
        if (name == "strdup" || name == "strndup") {
            Word size;
            if (!string_size(m, a, name == "strndup" ? b : kMax, size)) return false;
            const Word addr = allocate(size + 1);
            if (!addr) return errno_result(kNoMemory);
            if (!transfer(m, addr, a, size) || !write_le<1>(m, addr + size, 0)) {
                release(addr); return false;
            }
            return result(addr);
        }
        if (name=="memcmp" || name=="strcmp" || name=="strncmp" ||
            name=="strcasecmp" || name=="strncasecmp") {
            const bool fold=name=="strcasecmp" || name=="strncasecmp";
            const Word limit=(name=="strcmp" || name=="strcasecmp") ? kMax : c;
            const auto lower=[](std::uint8_t v) {
                return v>='A' && v<='Z' ? static_cast<std::uint8_t>(v+('a'-'A')) : v;
            };
            const Word bound = std::min(limit, kScanLimit);
            for (Word i = 0; i < bound; ++i) {
                std::uint8_t x, y;
                if (i > kMax - a || i > kMax - b ||
                    !m.read(a + i, &x, 1) || !m.read(b + i, &y, 1)) return false;
                if (fold) { x=lower(x); y=lower(y); }
                if (x != y) return result(static_cast<Word>(static_cast<int>(x) - static_cast<int>(y)));
                if (!x && name != "memcmp") return result(0);
            }
            return limit == bound && result(0);
        }
        if (name == "memchr" || name == "strchr" || name == "__strchr_chk" || name == "strrchr") {
            Word last = 0;
            const Word limit = name == "memchr" || name == "__strchr_chk" ? c : kMax;
            const Word bound = std::min(limit, kScanLimit);
            for (Word i = 0; i < bound; ++i) {
                std::uint8_t x;
                if (i > kMax - a || !m.read(a + i, &x, 1)) return false;
                if (x == static_cast<std::uint8_t>(b)) {
                    if (name != "strrchr") return result(a + i);
                    last = a + i;
                }
                if (!x && name != "memchr") return result(last);
            }
            return name != "__strchr_chk" && limit == bound && result(last);
        }
        return false;
    }
};

Bionic::Bionic(cpu::GuestMachine& guest, std::uint64_t base, std::size_t length)
    : state_(std::make_shared<State>(base, length)), guest_(guest) {}

const std::vector<std::string_view>& Bionic::supported_imports() {
    static const std::vector<std::string_view> names{
        "__errno", "malloc", "calloc", "realloc", "free", "malloc_usable_size",
        "memalign", "aligned_alloc", "posix_memalign", "memcpy", "memmove", "memset",
        "memcmp", "memchr", "strlen", "strnlen", "strcmp", "strncmp", "strcasecmp", "strncasecmp", "strchr",
        "strrchr", "strdup", "strndup", "strcpy", "strcat", "strncpy", "strncat",
        "strstr", "strcspn", "strpbrk", "__memcpy_chk", "__strlen_chk", "__strchr_chk",
        "__strncpy_chk", "__strncpy_chk2",
    };
    return names;
}

std::uint64_t Bionic::allocate(std::size_t bytes) {
    return state_->initialized() ? state_->allocate(bytes,16) : 0;
}

bool Bionic::bind(std::string_view name, std::uint64_t address) {
    const auto& names = supported_imports();
    if (!state_->initialized() || std::find(names.begin(), names.end(), name) == names.end())
        return false;
    return guest_.bind_import(address, [state = state_, name = std::string(name)](Machine& m) {
        return state->run(name, m);
    });
}

} // namespace swordfare::platform
