# Guest condition variables

Swordfare uses the Android ARM64 Bionic condition layout: a 32-bit flags and
sequence word, a waiter count, and 40 reserved bytes. See
[Bionic pthread_cond.cpp](https://android.googlesource.com/platform/bionic/+/main/libc/bionic/pthread_cond.cpp).
Static initialization and explicit init both work. Condition operations and
the matching mutexes stay in the guest. Host pthread condition variables and
futexes are not used.

A wait publishes the waiter and releases its mutex in one dispatcher step.
The scheduler saves guest registers and skips parked threads until a signal,
broadcast, mutex release, or deadline makes them runnable. A signal wakes one
waiter; broadcast wakes all. Wakeups are not stored for future waiters. On
resume, the caller reacquires its mutex before the return value, including
ETIMEDOUT, reaches guest code. Join and mutex contention also park instead
of polling. When a foreground call has blocked and no thread is runnable,
the scheduler sleeps until the next deadline, or reports deadlock when no
wake source exists. A parked worker does not prevent the next foreground
frame.

Conditions are process-private. Realtime and monotonic deadlines are
converted at entry to host steady-clock deadlines; realtime clock jumps
during the wait are not emulated. Destroying an object with registered
waiters returns EBUSY. Wait queues follow live guest threads; no separate
waiter quota was introduced.

## Verification on Fedora

The Android NDK fixture exercises atomic wait and release, one-waiter signal,
broadcast to two waiters, joins, destruction guards, monotonic timeout and
mutex reacquisition. It prints `CONDITION_VARIABLES_OK`.
Vanilla rendered 120 frames and shut down. Unchanged Kiwi RLSwordigo ran
680 frames, kept all 112 hooks and shut down cleanly. The unchanged Android
ReCaver build32 reached `menu.scene` and presented 120 frames; a framebuffer
capture verifies the rendered menu. ReCaver's C++ teardown still faults
when a font cleanup path encounters an invalid mutex. This is separate
from frame presentation and is not masked.
