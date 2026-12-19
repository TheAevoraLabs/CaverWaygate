// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#else
#include <unistd.h>
#endif

namespace swordfare::host {

inline bool binary_plan_stdin() noexcept {
#ifdef _WIN32
    // The inherited pipe contains an ELF-derived byte stream, not text.
    return ::_setmode(::_fileno(stdin), _O_BINARY) != -1;
#else
    return true;
#endif
}

inline std::uint64_t process_id() noexcept {
#ifdef _WIN32
    return static_cast<std::uint64_t>(::_getpid());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

// Linux AArch64 guest ABI, not host CRT clock IDs.
enum class GuestClock : std::int32_t { RealTime=0, Monotonic=1, ProcessCpu=2, ThreadCpu=3, BootTime=7 };
struct ClockValue { std::int64_t seconds=0, nanoseconds=0; };
int clock_time(GuestClock, ClockValue&) noexcept; // Returns Android errno, or 0.

constexpr unsigned guest_random_nonblock=1;
constexpr unsigned guest_random_entropy_pool=2;
struct RandomRead { std::size_t bytes=0; int error=0; };
RandomRead kernel_random(void*, std::size_t, unsigned) noexcept;

} // namespace swordfare::host
