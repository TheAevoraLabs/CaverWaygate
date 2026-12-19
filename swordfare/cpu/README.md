# Swordfare AArch64 CPU component

`GuestMachine` runs one guest AArch64 CPU through Dynarmic. It consumes
already relocated load spans with final permissions; it is not the ELF
loader. Guest stack and TLS memory must be mapped by its caller, then
registered with `configure_thread`. No process address is directly exposed
to guest code. No fastmem or direct page-table translation is enabled.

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
whole span before copying. No Dynarmic fastmem or page table is enabled.
