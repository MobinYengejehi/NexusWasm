# Cross-Program Interoperability

**Status:** Phase 11 scalar baseline. Host dispatch and a Core WebAssembly
scalar bridge are implemented. The acceptance gate remains open until the
maintainer verifies the target Windows build.

## Separate Stores, not a second linker

A Program owns its MainDomain / Store. Wasmtime Functions, Instances, Memories,
Tables, references and native pointers cannot cross Store ownership boundaries.
The Realm owns a Nexus interop Router; each Program has a host-only identity and
explicitly published endpoints.

```text
Program A / Store A
    scalar Wasm import (math.v1.add)
              |
       explicit ProgramLink
              |
   Realm Router: identity, contract,
   caller and receiver authority, budgets
              |
       owned scalar values
              |
Program B / Store B
    scalar Wasm export (add)
```

Same-Store modules still use native Wasm linking through Module Graph. This
mechanism does not change Module Graph's resolution rules or its synchronous
instantiation constraint. It also does not replace the Service Core or the
future WASI Component Model implementation.

## Host API

Include `<nexuswasm/ProgramInterop.hpp>` (also included by Program.hpp).

- `Program::Identity()`: opaque, non-owning ProgramIdentity; no integer-to-ID
  constructor. Identity survives Program moves and becomes stale on destruction
  or move-assignment over the Program.
- `Realm::DiscoverPrograms()` and `Realm::DiscoverEndpoints()`: host-only
  metadata, limited to live Programs in this Realm. Discovery does not grant
  authority.
- `Program::PublishEndpoint()` and `PublishAsyncEndpoint()`: publish a host
  handler under a typed contract and a fixed list of allowed caller identities.
  An empty list authorizes nobody.
- `Program::PublishExport()`: publish a real scalar Wasm function, verifying
  that the supplied Instance belongs to the receiver's MainDomain and that its
  actual signature matches. The supplied Instance handle is consumed, including
  on failure. A Program Module Graph can provide another handle to the same
  instance through GetInstance. No strong Store ownership is kept by the endpoint.
- `Program::BindEndpoint()`: create outbound authority to one exact receiver,
  endpoint name, version and signature. A duplicate binding is rejected; copies
  and multiple guest import aliases of a ProgramLink share its call budget.
  Cross-Realm and self-Program bindings are rejected.
- `ProgramLink::Call()`: synchronous host invocation. An async-only endpoint
  requires CallAsync; a Wasm Store that requires async also rejects sync calls.
- `ProgramLink::CallAsync()`: admit an explicitly polled and move-only
  ProgramCall with optional steady-clock deadline. No background threads.
- `Program::DefineInteropImport()`: install a conventional typed WebAssembly
  import under an explicit module/function name, backed by an already-authorized
  ProgramLink belonging to this Program. Uses the existing native async host
  continuation API; caller instantiation and execution use Phase 07 async APIs.

### Example: Wasm add in a second Program

Assume the host has a Runtime, and two compiled Core Wasm modules: server with
`(func (export "add") (param i32 i32) (result i32) ...)` and client importing
`math.v1.add` with the same signature and exporting `run(i32, i32) -> i32`.
Here `Take(result)` is an application helper that unwraps success or propagates
the error; it is not part of the NexusWasm API.

```cpp
auto realm = Take(runtime.CreateRealm());
auto client = Take(realm.CreateProgram());
auto server = Take(realm.CreateProgram());

const nexus::EndpointContract contract{
    "math.add", 1,
    { nexus::HostValueKind::I32, nexus::HostValueKind::I32 },
    nexus::HostValueKind::I32
};

// Receiving authority: only this client Program, up to 100 calls.
auto serverInstance = Take(server.MainDomain().Instantiate(serverModule));
Take(server.PublishExport(contract, { Take(client.Identity()) },
    std::move(serverInstance), "add",
    nexus::EndpointPolicy{ 100, 8, 4 }));

// Separate outbound authority: up to 50 calls, 8 request bytes, 4 response.
auto link = Take(client.BindEndpoint(Take(server.Identity()), contract,
    nexus::EndpointPolicy{ 50, 8, 4 }));

// The host can invoke the real Wasm export directly through the Router.
auto answer = Take(link.Call({ std::int32_t{19}, std::int32_t{23} }));
// std::get<std::int32_t>(answer) == 42

// Optional guest import. Deadline is relative to each call, in milliseconds.
Take(client.DefineInteropImport("math.v1", "add", link, 1000));
auto opening = Take(client.MainDomain().InstantiateAsync(clientModule));
while (Take(opening.Poll()) == nexus::AsyncPollStatus::Pending) {
    // Host event loop / scheduling opportunity.
}
auto instance = Take(opening.TakeInstance());
auto call = Take(instance.CallAsync<std::int32_t>(
    "run", std::int32_t{19}, std::int32_t{23}));
while (Take(call.Poll()) == nexus::AsyncPollStatus::Pending) {
    // Host event loop / scheduling opportunity.
}
auto result = Take(call.TakeResult()); // 42
```

A C/C++ Core Wasm client can declare this import with a compiler-supported
`import_module("math.v1")` / `import_name("add")` annotation. Other languages
can use their toolchains' corresponding Core Wasm import/export mechanism.
Cross-language toolchain binaries and WIT/Canonical ABI are separate acceptance
work; the current tests use real Core Wasm compiled from WAT. The baseline does
not automatically convert language-native strings, pointers or object layouts.

## Contract, authorization and accounting

A contract is pinned by name (1–128 ASCII characters), nonzero version,
0–64 scalar parameters and exactly one scalar result. Supported types are
i32, i64, f32 and f64. Argument and result types must match exactly;
there is no implicit coercion. No raw guest addresses are dereferenced and
no Store-owned Wasmtime object crosses between Programs.

The receiver's caller allowlist is an inbound Capability; creating the
ProgramLink is a distinct outbound Capability. Both are explicitly established
by the trusted host and pinned to the live identities. EndpointPolicy bounds
request bytes, response bytes and cumulative calls on both sides. Receiver
budgets are shared across its clients; each link has its own outbound budget.
Missing authorization, contract/policy errors, exhaustion or failed resource
admission do not charge a cumulative call. An admitted call consumes both
budgets even if it is cancelled, traps, times out or returns an invalid result.

This is peer endpoint authority, not a new ambient ServiceId: it does not
install service providers or grant service capabilities through ServiceScope.
Host services used by either Program remain subject to their own independent
authorization. Interop uses the existing Phase 10.5 resource accounting for
hierarchical control:

| ResourceId helper | Unit |
|---|---|
| InteropResources::OutboundCalls() | Live outbound calls |
| InteropResources::InboundCalls() | Live inbound calls |
| InteropResources::OutboundBytes() | Request plus declared response scalar bytes |
| InteropResources::InboundBytes() | Request plus declared response scalar bytes |

For example, the host may configure
`Take(realmScope.SetResourceLimit(nexus::InteropResources::OutboundCalls(), 8));`
to cap all concurrent outbound calls in that Realm.

Program, Realm and Runtime accounts aggregate the resource leases as in Phase
10.5. Every admitted call holds four leases until terminal completion,
cancellation or destruction. Failure rolls back any already acquired leases
before returning, without charging either cumulative account. Each individual
reservation is atomic across its ancestor chain; the four acquisitions are
sequential with rollback, not a multiresource transaction visible as atomic to
other threads inspecting ServiceScope. All interop use within a Realm must
follow the single-owner contract below. Scalar widths are 4 or 8 bytes; bytes
measure transport payload, not allocator overhead or total Wasm memory.

## Execution and lifecycle contract

- Realm interop operations and participating Store operations are serialized by
  the host on one logical owner. The host can hand off ownership sequentially
  with external synchronization. Concurrent calls or mutation from separate
  OS threads in the same Realm are not supported. ServiceScope's hierarchical
  resource accounting remains thread-safe as before. Do not detach/transfer a
  Program's MainDomain independently while interop is registered; moving the
  Program object itself is supported.
- At most one in-flight interop call may involve any given Program, either
  inbound or outbound. Independent pairs can overlap cooperatively. Nested
  calls involving an active Program (including cyclic calls) fail immediately
  with InteropBusy. This intentionally rejects acyclic nested calls too; a
  scheduler and wait graph may relax the restriction in a later increment.
  This conservative choice avoids waiting on a busy Store or introducing a
  deadlock-prone nested dispatch graph.
- A Wasm target uses its existing StoreExecutionState checks and native
  Wasmtime async future. Guest imports are native async host continuations;
  no Asyncify, std::async or worker-thread substitute. Caller termination
  destroys its continuation, dropping the callee ProgramCall and releasing the
  callee native future and both sets of reservations.
- ProgramCall admits immediately but begins handler work on its first Poll.
  Poll returns Pending or Ready; TakeResult returns the value/error exactly once.
  Cancel or dropping a pending ProgramCall releases the operation and leases.
  A completed result is an owned scalar independent of subsequent Program life.
  Cancellation does not roll back side effects or restore cumulative budgets.
- An optional deadline is checked before admission and at cooperative
  execution/poll boundaries. It is not a preemptive CPU timeout. It cannot
  interrupt a blocking host callback or a Wasm loop that never yields. Fuel,
  epoch interruption and production execution scheduling are distinct Phase 21
  work.
- Program closure marks its identity stale; endpoint discovery/binding and new
  calls fail. Pending operations observe closure at the next poll (or release
  on drop/cancel). A native callee future may keep its Store alive until that
  cleanup. Hosts must drain or drop their outstanding operations during
  shutdown; this is not immediate global live revocation. No replacement
  Program inherits the old identity or its bindings.
- Sync/async handler errors are returned through Result. Guest imports turn
  failures into traps using the existing native async frontend; structured
  recoverable guest errors are a future ABI feature.

## Phase 11 acceptance and remaining increments

The scalar baseline is covered by nexuswasm.program_interop:
two-sided denial, exact versions/types, duplicate bindings, separate call/byte
budgets, hierarchy and rollback, cyclic/reentrant rejection, cancellation,
deadline, stale identities, Program moves/destruction, real Wasm export
validation and traps, mixed scalar values, guest-to-guest calls in independent
Stores, suspended callee and drop of a suspended caller.

Remaining/explicitly not provided in this baseline:
heterogeneous owned buffers, strings/records, multi-result or void contracts,
a generated language SDK/WIT binding layer, async Module Graph instantiation,
the isolated WASI command Store as interop peer, nested interop chains and
multiplexed scheduling, live authority revocation or endpoint hot replacement,
hard execution interruption and cross-Realm/cross-Runtime brokers. Zero-copy
and shared memory remain separate governed transport work.
