#include "guest_pthread.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <limits>
#include <utility>

namespace swordfare::platform {
namespace {
// AOSP bionic libc/include/bits/pthread_types.h, LP64; never use host pthread structs.
using Attr = std::array<std::uint8_t, 56>;
using LockBytes = std::array<std::uint8_t, 56>;
std::uint64_t load(const Attr& data, size_t off, size_t count) {
    std::uint64_t result = 0;
    for (size_t i = 0; i < count; ++i) result |= std::uint64_t(data[off+i]) << (8*i);
    return result;
}
void store(Attr& data, size_t off, size_t count, std::uint64_t value) {
    for (size_t i=0; i<count; ++i) data[off+i]=static_cast<std::uint8_t>(value >> (8*i));
}
}
GuestPthread::GuestPthread(Machine& g, Current current, Wait wait)
    : guest_(g), current_(std::move(current)), wait_(std::move(wait)) {}

std::optional<GuestPthread::Attributes> GuestPthread::decode_attr(Word address) const {
    if (!address) return Attributes{};
    Attr data{};
    if ((address & 7) || !guest_.read(address,data.data(),data.size())) return {};
    const auto flags = load(data,0,4);
    const auto base = load(data,8,8);
    const auto size = load(data,16,8);
    const auto guard = load(data,24,8);
    // Only default scheduling and runner-allocated stacks are supported.
    if ((flags & ~Word{1}) || base || size < 16*1024 ||
        guard > std::numeric_limits<Word>::max()-size || load(data,32,8)) return {};
    return Attributes{base,size,guard,(flags & 1)!=0};
}

std::optional<GuestPthread::Machine::Import> GuestPthread::dispatch(std::string_view name) {
    constexpr std::string_view names[] = {"pthread_attr_init","pthread_attr_destroy","pthread_attr_setdetachstate",
        "pthread_rwlock_init","pthread_rwlock_destroy","pthread_rwlock_rdlock","pthread_rwlock_wrlock","pthread_rwlock_unlock"};
    const auto i = std::find(std::begin(names),std::end(names),name);
    if (i == std::end(names)) return {};
    return Machine::Import([this,name=*i](Machine& g){return execute(name,g);});
}
bool GuestPthread::execute(std::string_view name, Machine& g) {
    if (&g != &guest_) return false;
    const Word address=g.read_register(0), arg=g.read_register(1);
    const auto result=[&](int e){return g.write_register(0,static_cast<Word>(e));};
    if (name.substr(0,13)=="pthread_attr_") {
        Attr data{};
        if (!address || (address & 7)) return result(EINVAL);
        if (name=="pthread_attr_init") {
            const Attributes d{};
            store(data,16,8,d.stack_size); store(data,24,8,d.guard_size);
        } else if (name=="pthread_attr_destroy") {
            data.fill(0x42);
        } else {
            const auto detach=static_cast<std::uint32_t>(arg);
            if (detach>1 || !decode_attr(address) || !g.read(address,data.data(),data.size()))
                return result(EINVAL);
            store(data,0,4,detach);
        }
        return result(g.write(address,data.data(),data.size())?0:EINVAL);
    }

    LockBytes bytes{};
    if (!address || (address & 3) || !g.can_write(address,bytes.size())) return result(EINVAL);
    auto existing=locks_.find(address);
    if (name=="pthread_rwlock_init") {
        if (existing!=locks_.end()) return result(EBUSY);
        if (arg) {
            std::array<std::uint8_t,8> attributes{};
            if ((arg & 7) || !g.read(arg,attributes.data(),attributes.size())) return result(EINVAL);
            if (std::any_of(attributes.begin(),attributes.end(),[](auto b){return b!=0;})) return result(ENOTSUP);
        }
        return result(g.write(address,bytes.data(),bytes.size())?0:EINVAL);
    }
    if (!g.read(address,bytes.data(),bytes.size()) ||
        std::any_of(bytes.begin(),bytes.end(),[](auto b){return b!=0;})) return result(EINVAL);
    if (name=="pthread_rwlock_destroy") return result(existing==locks_.end()?0:EBUSY);
    const Word thread=current_?current_():0;
    if (!thread) return false;
    if (name=="pthread_rwlock_unlock") {
        if (existing==locks_.end()) return result(EPERM);
        auto& lock=existing->second;
        if (lock.writer==thread) lock.writer=0;
        else {
            const auto reader=lock.readers.find(thread);
            if (reader==lock.readers.end()) return result(EPERM);
            if (!--reader->second) lock.readers.erase(reader);
        }
        if (!lock.writer && lock.readers.empty()) locks_.erase(existing);
        return result(0);
    }
    const bool write=name=="pthread_rwlock_wrlock";
    if (existing!=locks_.end()) {
        auto& lock=existing->second;
        if (lock.writer==thread || (write && lock.readers.count(thread))) return result(EDEADLK);
        if (lock.writer || (write && !lock.readers.empty())) return wait_ && wait_();
    }
    auto& lock=locks_[address];
    if (write) lock.writer=thread;
    else {
        auto& depth=lock.readers[thread];
        if (depth==std::numeric_limits<unsigned>::max()) return result(EAGAIN);
        ++depth;
    }
    return result(0);
}
}
