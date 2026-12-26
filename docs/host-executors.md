# Host Executors and thread affinity (planned)

A Host Executor is a Host-defined execution context; examples include a game
main thread, rendering thread, audio control thread, or host I/O context.
It is separate from the M:N guest scheduler. The Nexus core must not depend
on MTA, CitizenFX, Lua, or a particular game engine.

## Service dispatch

A trusted provider declares which executor it requires. The guest cannot
select or spoof the executor to bypass policy. The service boundary
validates capability, operation, resource identity and payload; reserves
bounded queue and pending-operation resources; copies required guest
arguments into owned data; and submits a request to the named executor.

```text
Guest thread            Nexus scheduler         Host main executor
  GetMoney(handle)
    -> validate + enqueue ---------------------> queued request
    -> WaitingHostCall                         main-thread tick
                                                revalidate handle/lifetime
                                                execute native/Lua call
             completion/wakeup <--------------- owned result/error
    <- resume and return value
```

An executor registration is a future Host API (no new executor classes are
implemented in Phase 12). It supplies bounded queue admission, a wakeup
mechanism, lifetime/shutdown semantics, and a way to run tasks on the actual
required context. It may be drained by the Host's existing tick rather than
owning any new thread. No implicit OS worker is created just because an
executor exists. Guest worker selection and executor affinity are separate
policies.

## MTA integration example

For an MTA adapter, game state, player elements, game-native functions and
each thread-affine Lua state must be accessed only on MTA's verified main
thread. A worker invoking GetPlayerMoney or another native queues an owned,
typed request to the main executor. The guest suspends like an I/O wait
until the reply arrives. The main thread never blocks waiting for a guest
whose completion needs that same main thread.

Use generation-checked opaque handles rather than native object pointers
or Lua state pointers. An element may be destroyed between enqueue and
execution, or a resource may be stopped/restarted; revalidate authority,
generation, ownership and lifetime **on the executor** before any native
operation. Return a structured denial/cancellation/stale-handle error.
Never hold runtime/service locks across guest suspension or an external
callback. No raw guest buffer pointer survives enqueue; copy/validate
payloads, and copy results back only to a currently valid guest range.
Shared-memory APIs require separately designed synchronization and
TOCTOU rules.

A practical adapter model is one Runtime per host process/context, one
Realm for resources that may interoperate, one Program per resource, and
that resource's modules in its Module Graph. Distinct trust groups may
use distinct Realms. MTA server and client remain separate runtimes and
authority contexts. Resource restart creates a new Program identity and
invalidates previously pinned interop links and handles. It does not imply
a new native OS thread per resource.

## Deadlock and shutdown rules

- A main-thread executor must not synchronously wait for a guest that may
  require its own executor. Detect known dependency cycles and reject
  reentrant blocking calls; permit async submission with bounded pending work.
- Cancellation and timeout must account for whether a native request was
  queued, executing, or completed; do not promise rollback of executed
  side effects. Ignore stale/duplicate replies safely.
- Never run untrusted long-running guest work inline in the host executor
  drain. Use budgets, fairness and backpressure; the Host owns the tick.
- Drain/cancel queued work at resource or runtime shutdown. In-flight native
  work must complete safely before destroying its owning objects.
