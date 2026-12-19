# Guest anonymous virtual memory

## Observed ReCaver request

The unmodified Android ARM64 ReCaver ELF calls `mmap@plt` at ELF offset
`0xc06170` from a loop that increments the hint by 16 MiB, bounds pointers
below bit 47, and retries up to 30 times. The requested protection is 3
(RW), flags are 0x22 (anonymous private), FD is -1, and offset is zero.
At the runner boundary, the first request had no hint and asked for 131,072 bytes.
That matches the local LuaJIT `lj_alloc.c::mmap_probe`, not the executable
machine-code allocator. No ReCaver-specific selection or binary change is
needed.

## Contract

`GuestMachine` owns anonymous mappings in a disjoint guest address arena.
Addresses are integers seen by the guest, never host pointers or mappings.
Each new 4 KiB page is zero-filled. At most 128 MiB of anonymous backing
is committed per machine; holes are reusable and page lifetime is owned by
the machine. Mappings can contain PROT_NONE pages. Protection changes are
validated before publication and W+X is refused. Partial unmap and
protection changes are page-granular. Remap supports shrink, in-place growth
and MAYMOVE for one contiguous allocation with uniform permissions. Failed
growth retains the previous mapping. An exact non-replacing mmap is
supported in the guest arena. Out-of-arena hints fall back to a free range.

The Android adapter exposes `mmap/mmap64`, `munmap`, `mprotect` and
`mremap` (and their AArch64 syscall numbers), with guest errno on failure.
File-backed/shared, destructive MAP_FIXED, fixed remap and extra mapping
flags are not implemented. These limits are intentional; the bridge
does not impersonate the host memory manager or forward arbitrary system
calls. The core uses owned C++ storage and no platform mapping calls.

The static Dynarmic direct RW table is never populated with recyclable
pages. Dynamic reads/writes use checked callbacks, including spanning page
boundaries. A mapping lifetime or permission change drops cached views,
exclusive state and translated code before further guest execution.
Long-lived stock detour entries cannot target recyclable pages.

## Validation

`swordfare/cpu/test-local.sh --guest-machine` covers mappings, read and write
permissions, zeroing, partial unmap, remap, accounting, and recompilation
of rewritten code when the mapping returns to RX, with RW acceleration both
on and off. The Android guest-services fixture also tests named libc and
direct syscall mappings, an atomic failing mprotect, unmap, and remap.

On the Yoga, stock completed 120 frames. Unchanged Kiwi RLSwordigo kept
112 hooks installed, accepted desktop controls, completed 680 gameplay
frames and shut down. The unchanged ReCaver guest completed all 77 native
initializers, obtained allocator mappings and progressed to `getenv` in
`Native.setupApplication`. That was the first blocker after the VM change; the private guest environment
and startup fixes, including [guest conditions](GUEST-CONDITIONS.md),
subsequently reached the menu and rendered 120 frames.
