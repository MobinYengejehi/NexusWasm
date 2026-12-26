# Execution Scheduler — M:N architecture (planned)

## Decision

NexusWasm must support scheduling **M guest execution threads onto N native
host workers**, including M:1 and 1:1 configurations. A guest thread is not
an OS thread. The Host owns the execution policy and decides how many native
workers exist, where they run, and which execution contexts may use them.
No guest `std::thread` call implicitly creates a native worker.

The current Store lease prevents overlapping Store operations under a
single-logical-owner contract. The native async API is manually polled.
Neither of these is an M:N scheduler today.

```text
Runtime
  Scheduler / readiness queues / timers
    Realm A
      Program P
        guest thread 0 -> execution context / Store lease
        guest thread 1 -> execution context / Store lease
      Program Q
        guest thread 0 -> execution context / Store lease

  Host-defined execution workers: [W0] [W1] ... [WN-1]
  Host executors: main/game, render, audio-control, ...
```

The Runtime's scheduler can select any runnable context allowed by Host
policy. The selected context must acquire exclusive ownership before
entering Wasmtime. A suspended continuation still owns its Store according
to backend requirements; releasing a native worker is not the same as
allowing another operation into that Store. A different Store/context may
run on the released worker.

## Host configuration

Support an externally driven event loop (Host calls a bounded tick/poll),
a single worker, a Host-provided synchronized pool, and optionally a
Nexus-owned pool only when the Host explicitly opts in. Expose configurable
total native workers, per-Program parallel execution, affinity, priorities/
fairness and queue limits; a Program can have more live logical threads than
concurrent native workers. A single-worker configuration must still allow
other logical contexts to progress while one waits on I/O.

Use Phase 10.5 live reservations at Runtime/Realm/Program/Instance scopes:
guest threads, stacks/TLS, runnable or waiting tasks, timers, pending
operations, queue items, allocated bytes, and later CPU/epoch/fuel budgets.
Each reservation has a clear acquisition and release point. A limit of two
live guest threads means creation of a third is denied until a thread exits
and its resources have been safely reaped. Define whether the initial
thread counts in each public limit; the default contract proposed here is
that it counts. Concurrent execution slots are a separate budget.

## State model

```text
Created -> Ready -> Running
                  |     -> Ready (yield or supported time slice)
                  |     -> WaitingIO
                  |     -> WaitingHostCall
                  |     -> WaitingSync (mutex, condition, join, timer)
                  |     -> Completed / Trapped / CancelPending
                  |
                  <- wake/completion/timeout/cancellation
```

Wait registration and state transition must be atomic with respect to
completion; prevent lost wakes, double resumes, and stale completion after
cancellation. `recv` on a non-ready socket suspends only the calling guest
context, registers interest with the poll provider, and releases native
worker capacity. If another guest calls `recv` it receives its own wait
record, even on the same socket where allowed by provider semantics.
Readiness does not guarantee successful read: retry nonblocking I/O according
to the service contract. No busy loop and no blocking a sole worker awaiting
another logical context.

The scheduler must be fair and avoid starvation; timers, backpressure and
bounded tick budgets protect the host main loop. Cancellation must cooperate
with the backend. Do not terminate an OS thread, force-unlock a guest mutex,
or destroy a Store while a continuation still owns it.

## Backend feasibility gates

Before promising standard threading or migration, demonstrate with the pinned
Wasmtime C API and guest ABI:

1. Concurrent Stores can share exactly the required SharedMemory without
   crossing Store-owned function/table handles; verify stack, TLS, allocator,
   globals, imports and instance identity for each guest thread.
2. Native async continuation polling, cancellation, ownership and any
   supported worker migration are proven. If a continuation is thread-affine,
   pin it to a worker/executor; do not assume arbitrary migration.
3. Wasm atomic wait/notify, pthread futex behavior, mutexes and condition
   variables must suspend logical execution without blocking an only native
   worker, or a supported adapter/backend mechanism must be designed. Native
   blocking atomics cannot silently be treated as cooperative waits.
4. CPU-bound Wasm needs a proven resumable yield/time-slice mechanism or
   documented cooperative yield. Fuel/epoch traps are useful for terminating
   runaway work but must not be described as resumable scheduling unless
   the backend actually supports that path.
5. Tests: M:1 progress, M:N parallel execution, quotas and repeated reuse,
   wait/wake ordering, mutex/condvar/join, cancellation on shutdown,
   fault isolation, per-Store ownership, fairness and host-main-thread
   executor integration. Exercise the supported C++/pthread ABI and platforms.

Phase 15 establishes shared memory, Phase 16 proves threading + M:N baseline,
Phase 17 integrates Host Executors, Phase 21 hardens admission, budgets,
interruption, observability and stress behavior.
