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
