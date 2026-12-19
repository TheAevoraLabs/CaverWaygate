# Swordfare native session ABI 1.0

The public C contract is [swordfare_abi.h](../../swordfare/abi/swordfare_abi.h).
It is a native ABI **inside** the isolated Swordfare runner. It does not
load Swordfare into Waygate, share host pointers across processes, define
an IPC protocol, or make an Android native object directly callable by
the launcher. Keep the Waygate-to-runner process boundary.

## Wiring into the real runner

1. Compile `swordfare/abi/adapter.cpp` into the runner.
2. Wrap the runner's real session state in an implementation of
   [Backend](../../swordfare/abi/backend.hpp). Its factory takes copied
   UTF-8 paths for the stock package, assets directory, and writable state
   directory. It should verify and open them through the runner's existing
   loader/path policy. ABI span validation is not path authorization.
3. In the runner, construct `swordfare::abi::Runtime` with that factory
   and pass its `native_handle()` to the `create` function from
   `swordfare_get_api(SWORDFARE_ABI_MAJOR)`.
4. Translate authorized runner actions to `start`, `submit_input`,
   `step`, `get_status`, and `stop` calls. Destroy each returned session
   exactly once. Initially advertise only the capability bits the real
   backend supports. In particular, a startup probe alone owns neither
   arbitrary player input nor a continuous presentation loop.

No production backend ships in this adapter. The existing probe is not
converted into a long-lived gameplay session by linking the adapter. The C
test uses a deterministic backend to verify the contract, not game boot.

## Rules for callers and backends

- A runtime factory and each session are tied to their creating host
  thread. Do not dispatch concurrently or hand a session to a renderer
  thread. A wrong-thread call is rejected; the original thread still owns
  the handle. A runtime need only live through its own `create` calls;
  any resources the backend borrows must outlive the created sessions.
- Check major version and table size. Set `struct_size` on config, status,
  and optional error records. A short record is rejected. Keep flags and
  reserved fields zero. The v1 input record is exactly 16 bytes.
- Config paths are nonempty UTF-8 byte spans of at most 4096 bytes. They do
  not need a trailing NUL. The adapter copies them before the factory call.
- Created → running → stopped is the successful path. A backend
  operation failure puts the session in failed state; status and cleanup
  remain allowed. Stop can also close a never-started session and can be
  repeated after success. This ABI does not restart stopped sessions.
  Destroy attempts any pending cleanup, consumes the handle even when
  backend cleanup reports an error, and never leaks an exception across C.
  Null handles, invalid error structures, and wrong-thread calls are
  rejected before ownership is consumed.
- Step durations are 1..250,000 microseconds. Input batches contain at
  most 64 items. A whole batch is validated before the backend sees it.
  Axes use signed Q16 in -65536..65536; normalized touch coordinates use
  unsigned Q16 in 0..65536. Only known button/axis IDs and touch IDs
  0..15 are legal. A backend consumes an input batch synchronously.
- `required_capabilities` gates creation. Available bits are supplied by
  the backend at creation, not inferred from build options. An unsupported
  operation is distinct from a backend failure. The successful step
  counter is not a rendering metric; engine ticks and presented frames
  come from the backend. Frames are reported as zero without video.
- Error strings are NUL-terminated and at most 191 printable ASCII bytes.
  Do not put paths, credentials, guest data or other private details in
  backend diagnostics. The adapter substitutes a generic message for an
  escaped C++ exception.
- An opaque handle must come from this adapter and remain live during the
  call. No ABI can safely dereference a fabricated host pointer supplied by
  an untrusted process; deserialize and validate IPC data separately.

## Verification

On Fedora, run:

```sh
bash swordfare/abi/test-local.sh
```

It links a strict C11 harness to the C++17 adapter, exercises lifecycle and
actual routing into a test backend, checks capability and input limits,
verifies deterministic tick counts, and checks typed errors, cleanup,
exception containment and owning-thread enforcement.

### Legacy process lifecycle in Waygate

The host session ABI and guest SRE interfaces are unchanged. With
`SWORDF_RCSP_EVENTS=1` the runner writes `RCSP/1 hello`, a
`RCSP/1 capabilities {…}` record, `RCSP/1 ready` after the guest view
starts, and `RCSP/1 closed` after cleanup. Waygate consumes readiness
and captures all output in its log. Process failures return a structured
launcher error from exit status and the details stay in the log.
The ELF plan occupies stdin; graceful stop uses the per-session marker
file, not an RCSP stdin command. No input, telemetry, or mod commands
are advertised by this transport.

Legacy also emits the bounded, typed
`RCSP/1 display-settings {"fullscreen":false,"resolution":"auto","pixelWidth":960,"pixelHeight":540}`
event on F4 in a Waygate session. The launcher opens its own GPUI window;
no graphics handles or pointers cross the process boundary. Apply writes
an atomic, per-session display mailbox containing only one mode and one
preset in a short line. The SDL thread consumes it and applies the mode;
the change does not rewrite persistent Waygate settings. Runtime refusal
is reported with `RCSP/1 display-error` and a diagnostic log line. Neither
the ELF stdin nor guest SRE ABI is repurposed.
