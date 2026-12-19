#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace swordfare {
class Gles1Context;
namespace cpu { class GuestMachine; }
namespace graphics {
// One bridge per guest/context; destroy before releasing the host context.
// guest_strings must denote a free 64KiB range (pass 0 to disable glGetString).
class GuestGles1 {
public:
    GuestGles1(Gles1Context&, std::uint64_t guest_strings);
    ~GuestGles1();
    GuestGles1(const GuestGles1&) = delete;
    GuestGles1& operator=(const GuestGles1&) = delete;
    // Call before running the guest: publishes a read-only guest string pool.
    bool Initialize(cpu::GuestMachine&);
    bool Dispatch(const std::string& name, cpu::GuestMachine&);
    static bool Supports(const std::string& name);
    bool Available(const std::string& name) const;
    static const std::vector<std::string>& Entrypoints();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
}
