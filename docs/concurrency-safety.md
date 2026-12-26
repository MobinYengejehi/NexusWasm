# Concurrency safety and Host failure containment (planned)

The principal goal is preventing a guest bug from crashing or corrupting
the embedding process, particularly a game server/client with main-thread
state. It is not to guarantee a correct guest program or automatically
repair data races, application state ordering or guest deadlocks.

## Mandatory isolation and safety

- Guest code stays in validated WebAssembly; no native pointer or unchecked
  host memory references. Only authorized WebAssembly shared memory may
  be shared across guest contexts.
- One active logical owner per Store; no cross-Store Wasmtime handles,
  concurrent unsafe API access, or continuation teardown while live.
- Native providers enforce resource capability checks, type/generation/
  lifetime, validated ranges and bounded allocations. Copy inputs that
  outlive an access; inspect shared-memory communication with explicit
  synchronization and TOCTOU guards.
- Thread-affine Host state, including game-native and Lua state, is accessed
  only through its registered Host Executor. Host-owned state must not be
  directly writable by guests. See [Host Executors](host-executors.md).
- No Host locks held across suspension, foreign callbacks or waits for
  another executor. Define a lock order; callbacks must be exception-safe.
  Use generation tokens for late messages and complete each wait at most
  once. Enforce queue and pending-operation admission and fair budgets.

## Deadlock, races and unavailability

A guest-level data race may produce wrong guest data; its developer is
responsible for synchronization. Detecting all guest data races/deadlocks
is not possible in the general case. Optional development-mode wait-for
graphs, lock tracing, timeout diagnostics and sanitizers can expose some
issues. A runtime-controlled thread/executor dependency cycle can be
rejected or cancelled when the runtime actually knows the edges.

A hung guest must not monopolize the main thread. Use bounded scheduler
ticks, I/O deadlines, watchdogs, quotas, fuel/epoch and supported
interruption. A deadline alone does not interrupt an executing Wasm loop.
Cancellation is cooperative unless a proven backend interruption
mechanism exists. Never terminate a native thread or arbitrarily unlock a
guest mutex; stop admissions, mark the culprit context, unwind or cancel
safely, and reclaim its resources only when execution has ended.

## Guarantees and limits

Wasmtime isolation and audited Host boundaries are essential, but an
in-process native runtime, unsafe provider, compiler bug, OOM or OS issue
can still crash a process. Do not claim absolute crash-proof isolation.
For stronger fault isolation against hostile or untrusted native
extensions, consider a process boundary as an optional deployment mode.
Stress/fuzz/sanitizer tests must exercise cross-thread lifecycle, stale
handles, reentrancy, deadlocks, backend traps, cancellation and repeated
resource restarts before production readiness.
