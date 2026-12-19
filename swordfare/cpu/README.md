# Swordfare AArch64 CPU component

`GuestMachine` runs one guest AArch64 CPU through Dynarmic. It consumes
already relocated load spans with final permissions; it is not the ELF
loader. Guest stack and TLS memory must be mapped by its caller, then
registered with `configure_thread`. No process address is directly exposed to guest code. Callback-only
translation is the default. Do not enable Dynarmic fastmem.

For each named host import, the loader gives its relocation a unique,
4-byte-aligned guest address in the reserved import range and the host
binds the same address with `bind_import`. A host handler reads and writes
AAPCS64 arguments/results using the register, stack and checked-memory
surface. Calls resume via guest LR. Unbound imports, unsupported system
calls, denied accesses and non-executable fetches stop instead of falling
through to host behavior. Interpret the tick budget as a Dynarmic
block-accounted execution budget, not a strict wall-clock timeout for a
host callback. Install only trusted host handlers.

This slice models one CPU and one guest thread. It provides the scalar
AArch64 FP register bits, TPIDR_EL0, and same-CPU exclusive access.
It does not implement OS scheduling, exceptions as Linux signals,
cross-thread atomic interactions, or automatic mapping/protection changes
from guest code.

Local test, with the prebuilt Dynarmic development dependency:

```sh
bash swordfare/cpu/test-local.sh --guest-machine
bash swordfare/cpu/test-local.sh
```

The second command is the original isolated synthetic smoke. It also
accepts `--vector2-probe-bytes` to execute only the pinned, unmodified stock
1.4.13 constructor from the verified preflight byte producer.

## Checked-memory microbenchmark

`bash swordfare/cpu/bench-memory-local.sh` builds an optimized runner for
a synthetic AArch64 instruction loop. It times 64 copies of 4 MiB through
Dynarmic callbacks after JIT warm-up and checks the copied bytes. Set
`CPU_IMPL` to an older `guest_machine.cpp` with the same header/API to
compare implementations under the same test. This measures callback
throughput, not gameplay FPS or scene load times.

The locality cache has separate read, write and execute entries for
immutable guest region metadata. Only checked copies within the cached
region use the short path. Cross-region operations still preflight the
whole span before copying. No Dynarmic fastmem is enabled.

### Optional low RW page table

Use `GuestMachine(/*enable_rw_page_table=*/true)` when profiling the
runner against the callback-only default. It allocates an 8 MiB flat
Dynarmic table for guest data addresses below 4 GiB. Only complete
4 KiB read/write, non-executable pages within one immutable host-owned
region can populate it. Read-only or executable regions, partial pages,
unsigned-high addresses, and page-spanning multibyte operations retain
checked callbacks. High address mirroring is disabled. Instruction fetch
and exclusive operations keep their checked paths. The table and mapped
buffers outlive the JIT; there is no unmap/reprotect API.

The benchmark alternates table off/on. Pass `--readonly-source` for a
mixed RO-read/RW-write workload. On Fedora Yoga, three release runs had
median 0.169 → 0.064 s copying 256 MiB from RW pages, but 0.173 → 0.200 s
with a read-only source. This is not a claim about game speed; use real
scene timings before enabling it by default. The guest-machine test
exercises both modes, including cross-page unaligned accesses and
non-mirrored addresses at/above 4 GiB.

## Guest PC profiling

Call `guest.set_profile_slice(250000)` before the suspect top-level
call, then retrieve `guest.recent_pc_profile()`. This continues the same
JIT and guest state across budget stops. It keeps the top-level tick
budget and accumulates the guest interval across host import dispatch.
Only the last 512 non-gate, Dynarmic block-boundary stop addresses are
retained. The result reports total samples, the retained count, and a
descending frequency list of exact retained addresses/counts. Guest
addresses are runtime VAs; subtract the verified image load bias for
ELF disassembly.

This is guest tick sampling, not a wall-time profiler: blocking host
I/O and host service time are not attributed to guest PCs. Interval
stops can overrun by part of a translated block. Turn profiling off
using `guest.set_profile_slice(0)`; the next top-level call then runs
without sampling, as before.
