#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace swordfare::cpu {

struct Permissions { bool read = false; bool write = false; bool execute = false; };
enum class CallStatus {
    returned, busy, invalid_entry, invalid_thread, memory_fault,
    guest_exception, unsupported_instruction, import_failed, tick_limit, thread_deadlock
};
struct ImportTransition {
    std::uint64_t gate;
    std::uint64_t caller_lr;
};
struct ImportTime { std::uint64_t gate, calls, nanoseconds; };
struct PcSample {
    std::uint64_t pc;
    std::uint32_t count;
};

struct PcProfile {
    std::uint64_t total_samples = 0;
    std::size_t retained_samples = 0;
    // Exact counts for the retained window, most frequent first.
    std::vector<PcSample> sites;
};

struct CallResult {
    CallStatus status;
    std::uint64_t value = 0;
    std::uint64_t pc = 0;
    std::uint64_t fault_address = 0;
};

// Single host thread only. This is an AArch64 userspace execution component,
// not an ELF loader or syscall implementation. All addresses are guest virtual.
class GuestMachine {
public:
    using Address = std::uint64_t;
    using Import = std::function<bool(GuestMachine&)>;
    static constexpr Address return_address = 0x00007fffffff0000;
    static constexpr Address import_begin = return_address + 0x1000;
    static constexpr Address import_end = import_begin + 0x10000;
    // Lifetime allocation limit: original/pristine tokens are never reissued,
    // including after an installed detour is removed.
    static constexpr std::size_t max_guest_detours = 1024;

    GuestMachine();
    // Optional Dynarmic table for immutable, fully mapped RW pages below
    // 4 GiB. Off by default. All other accesses keep checked callbacks.
    explicit GuestMachine(bool enable_rw_page_table);
    ~GuestMachine();
    GuestMachine(const GuestMachine&) = delete;
    GuestMachine& operator=(const GuestMachine&) = delete;

    // Regions are owned, zero-filled after the initializer, and cannot overlap.
    // Pass final permissions and an already relocated initializer from the loader.
    // W+X mappings are rejected; use a separate staging buffer for relocations.
    bool map_region(Address base, std::size_t size, Permissions,
                    const std::uint8_t* bytes = nullptr, std::size_t byte_count = 0);
    // Page-granular, anonymous private virtual memory. Dynamic pages never
    // use the static RW fast table. All changes are on a paused executor.
    enum class VmError { none, invalid, no_memory, busy, exists, protection };
    struct VmResult { Address address=0; VmError error=VmError::none; };
    static constexpr std::size_t vm_page_size=4096;
    static constexpr std::size_t vm_budget=128ull<<20;
    static constexpr Address vm_begin=0x60000000,vm_end=0xa0000000;
    VmResult map_anonymous(Address hint,Address size,Permissions,bool no_replace=false);
    VmError unmap_anonymous(Address base,Address size);
    VmError protect_anonymous(Address base,Address size,Permissions);
    VmResult remap_anonymous(Address base,Address old_size,Address new_size,bool may_move);
    std::size_t anonymous_bytes() const noexcept;
    bool read(Address, void*, std::size_t) const;
    bool write(Address, const void*, std::size_t);
    bool can_write(Address, std::size_t) const;
    bool can_execute(Address, std::size_t) const;
    bool configure_thread(Address stack_top, Address tls = 0);
    bool bind_import(Address, Import);
    // Cooperative guest threads share the guest address space, never host
    // threads. The caller owns the isolated guest stack and TLS mappings.
    bool start_thread(Address id, Address entry, Address arg, Address stack_top,
                      Address tls, Address errno_ptr, Import on_exit = {});
    Address current_thread() const noexcept;
    Address errno_address(Address fallback) const noexcept;
    bool retry_import_after_yield();
    using WaitClock=std::chrono::steady_clock;
    // Park the current import until explicit wake or a host-monotonic
    // deadline. The same guest import is resumed with its original registers.
    bool park_import(std::optional<WaitClock::time_point> deadline={});
    void wake_thread(Address id);
    bool thread_pending(Address id) const noexcept;
    std::optional<Address> thread_result(Address id) const noexcept;
    bool release_thread(Address id);

    // Runner-owned gameplay redirection. Code bytes and memory permissions
    // are unchanged. The original entry is a guest-only continuation.
    std::optional<Address> install_guest_detour(Address target, Address replacement);
    bool set_guest_detour_enabled(Address original, bool enabled);
    bool remove_guest_detour(Address original);
    std::optional<Address> pristine_guest_entry(Address original) const;
    // From an import handler, call a guest function on the current guest stack.
    // On a normal return, finish publishes the host service result in guest x0.
    bool schedule_callback(Address entry, std::array<std::uint64_t, 8> args, Import finish);

    // Registers x0..x30 only. Imports set x0 and return true on success;
    // exceptions thrown by the handler are converted to import_failed.
    std::uint64_t read_register(std::size_t) const;
    bool write_register(std::size_t, std::uint64_t);
    std::uint32_t read_float_bits(std::size_t) const;
    std::uint64_t read_double_bits(std::size_t) const;
    bool write_float_bits(std::size_t, std::uint32_t);
    bool write_double_bits(std::size_t, std::uint64_t);
    Address stack_pointer() const;

    // At most 24 most recent attempted host dispatches, oldest first.
    // Cleared on a new top-level call. Contains guest addresses only.
    std::vector<ImportTransition> recent_imports() const;

    // 0 disables sampling. Otherwise request stops at guest tick intervals;
    // Dynarmic stops at JIT block boundaries. Cannot change during a call.
    bool set_profile_slice(std::uint64_t guest_ticks);
    // Last top-level call only. Retains the last 512 budget-stop guest PCs.
    PcProfile recent_pc_profile() const;
    std::vector<ImportTime> recent_import_times() const;

    // Successful/failed calls share guest mappings and TLS. Every top-level
    // call starts with reset integer/FP state and the configured SP.
    CallResult call(Address entry, std::array<std::uint64_t, 8> args = {},
                    std::uint64_t tick_budget = 10'000'000,
                    std::array<std::uint64_t, 8> scalar_fp_bits = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace swordfare::cpu
