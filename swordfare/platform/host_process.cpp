// SPDX-License-Identifier: GPL-3.0-only
#include "host_process.h"

#include <cerrno>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <limits>
#else
#include <sys/random.h>
#include <time.h>
#endif

namespace swordfare::host {

#ifdef _WIN32
namespace {
constexpr std::uint64_t ticks_per_second = 10'000'000; // Windows 100 ns units.
std::uint64_t as_ticks(FILETIME time) noexcept {
    return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}
}
#endif

int clock_time(GuestClock id, ClockValue& out) noexcept {
#ifdef _WIN32
    constexpr int invalid_argument=22, io_error=5; // Linux AArch64 errno.
    std::uint64_t ticks=0;
    switch (id) {
        case GuestClock::RealTime: {
            constexpr std::uint64_t unix_epoch=116'444'736'000'000'000ULL;
            FILETIME time{};
            ::GetSystemTimePreciseAsFileTime(&time);
            const auto utc=as_ticks(time);
            if (utc < unix_epoch) {
                const auto delta=unix_epoch-utc;
                const auto remainder=delta%ticks_per_second;
                out={-static_cast<std::int64_t>(delta/ticks_per_second)-(remainder!=0?1:0),
                    remainder ? static_cast<std::int64_t>((ticks_per_second-remainder)*100) : 0};
                return 0;
            }
            ticks=utc-unix_epoch;
            break;
        }
        case GuestClock::Monotonic: {
            ULONGLONG unbiased=0;
            if (!::QueryUnbiasedInterruptTime(&unbiased)) return io_error;
            ticks=unbiased;
            break;
        }
        case GuestClock::BootTime: ticks=::GetTickCount64()*10'000ULL; break;
        case GuestClock::ProcessCpu: case GuestClock::ThreadCpu: {
            FILETIME start{}, end{}, kernel{}, user{};
            const bool ok=id==GuestClock::ProcessCpu
                ? ::GetProcessTimes(::GetCurrentProcess(),&start,&end,&kernel,&user)!=0
                : ::GetThreadTimes(::GetCurrentThread(),&start,&end,&kernel,&user)!=0;
            if (!ok) return io_error;
            ticks=as_ticks(kernel)+as_ticks(user);
            break;
        }
        default: return invalid_argument;
    }
    out={static_cast<std::int64_t>(ticks/ticks_per_second),
        static_cast<std::int64_t>((ticks%ticks_per_second)*100)};
    return 0;
#else
    clockid_t host_id;
    switch (id) {
        case GuestClock::RealTime: host_id=CLOCK_REALTIME; break;
        case GuestClock::Monotonic: host_id=CLOCK_MONOTONIC; break;
        case GuestClock::BootTime: host_id=CLOCK_BOOTTIME; break;
        case GuestClock::ProcessCpu: host_id=CLOCK_PROCESS_CPUTIME_ID; break;
        case GuestClock::ThreadCpu: host_id=CLOCK_THREAD_CPUTIME_ID; break;
        default: return EINVAL;
    }
    timespec value{};
    if (::clock_gettime(host_id,&value)!=0) return errno;
    out={value.tv_sec,value.tv_nsec};
    return 0;
#endif
}

RandomRead kernel_random(void* data, std::size_t size, unsigned flags) noexcept {
#ifdef _WIN32
    // CNG's system generator has no Linux entropy-pool or nonblocking flags.
    if (flags & ~(guest_random_nonblock|guest_random_entropy_pool)) return {0,22};
    if (flags) return {0,95};
    if (size > (std::numeric_limits<ULONG>::max)()) return {0,22};
    if (!size) return {};
    if (!data) return {0,14};
    const auto status=::BCryptGenRandom(nullptr,static_cast<PUCHAR>(data),
        static_cast<ULONG>(size),BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return status>=0 ? RandomRead{size,0} : RandomRead{0,5};
#else
    static_assert(GRND_NONBLOCK==guest_random_nonblock && GRND_RANDOM==guest_random_entropy_pool);
    const auto bytes=::getrandom(data,size,flags);
    return bytes<0 ? RandomRead{0,errno} : RandomRead{static_cast<std::size_t>(bytes),0};
#endif
}

} // namespace swordfare::host
