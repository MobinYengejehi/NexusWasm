# Resource Governance

NexusWasm separates service-call budgets from live resource quotas. The Phase
09 service dispatcher already accounts cumulative calls. Phase 10.5 adds a
generic hierarchical reservation primitive for resources whose lifetime spans
multiple service calls.

## Generic resource quotas (implemented in Phase 10.5)

A host identifies a resource with a namespaced `ResourceId`, configures an
optional limit at any Runtime / Realm / Program / Instance scope, and reserves
units through an RAII `ResourceReservation`:

```cpp
const nexus::ResourceId sockets{ "nexus.network.sockets" };

// Limits aggregate all descendants of each scope.
root.SetResourceLimit(sockets, 100);
realm.SetResourceLimit(sockets, 20);
program.SetResourceLimit(sockets, 8);

// A successful lease consumes one unit at every ancestor account.
auto reservation = program.ReserveResource(sockets, 1);
if (!reservation)
{
    return reservation.GetError();
}

// Keep the move-only reservation alive for the socket lifetime.
// Destroying it or calling Reset() releases the units at every ancestor.
```

The implementation checks all ancestors under the Runtime registry lock before
changing any counter. A failed reservation changes no usage. The effective
limit is the minimum configured limit along the scope chain; a child cannot
widen a parent limit. Reservations are move-only and release their units when
the lease is destroyed or reset. `GetResourceUsage()` returns root-to-origin
snapshots, the effective limit, and the remaining capacity.

Each `ResourceId` represents exactly one unit domain; every scope and service
using the same ID must agree on the unit (for example, all reservations for
`nexus.thread.stack_bytes` are bytes, while `nexus.thread.concurrent` counts
threads). Do not mix units under one resource name.

Resource names are stable semantic identifiers, for example:

```text
nexus.thread.concurrent
nexus.thread.stack_bytes
nexus.network.sockets
nexus.filesystem.descriptors
nexus.audio.streams
nexus.gpu.buffers
```

These are semantic resource names, not resources automatically detected by
the runtime. A service must reserve its corresponding resource before
allocating the native/Guest resource and retain the lease until that resource
is actually released. Phase 13 implements `nexus.filesystem.descriptors`
(one unit per live virtual file/directory descriptor, including preopens and
excluding stdio), exposed via `FileSystemService::Descriptors()`. Other
example service resources remain planned. Phase 13.5 applies the same live
descriptor accounting to native and routed filesystem handles. Native file
growth and directory listing are separately bounded; they are not aggregate
disk quotas. See [Native FileSystem](native-filesystem.md).

## Scope hierarchy

```text
Runtime
 └── Realm
      └── Program
           └── Instance
```

Every reservation is charged to all ancestors. For example, a Realm limit of
20 sockets, Program limit of 8, and Instance limit of 2 are enforced together.
Ten Instances cannot bypass the Program or Realm limit by each remaining below
their local limit.

## Service call policy versus resource quota

`ServicePolicy` currently provides:

- operation allowlist (`operations`)
- maximum encoded request bytes (`maxRequestBytes`)
- cumulative dispatched call budget (`maxCalls`)
- maximum provider response bytes (`maxResponseBytes`)

`maxCalls` is cumulative and is not refunded when a provider call finishes.
It is suitable for call budgets, not concurrent resources. `maxResponseBytes`
is enforced after the provider returns; an oversized response is rejected and
the already-dispatched attempt remains charged.

Resource reservations are separate from Capability and ServicePolicy:

- Capability answers whether the scope may use a service.
- ServicePolicy narrows allowed operations and bounds one request/response and
  cumulative call attempts.
- Resource limits bound live units held at the same time.

A provider or service must use `ReserveResource()` explicitly. The generic
provider callback intentionally does not receive a `ServiceScope`; the
service-specific frontend/adapter that owns the caller's scope should acquire
the lease before creating a long-lived resource and keep that lease in its
resource-handle table until close/release. This avoids giving a host provider a
Runtime/Store handle or encouraging a provider callback to capture a strong
reference to its own scope (which can create an ownership cycle). Installing a
provider or setting a resource limit does not grant service capability.

## Service-specific policy

Generic resource units are not a replacement for domain-specific policy.
When Network Service is implemented, its operation allowlist can distinguish
`tcp.*` from `udp.*`; omitting `udp.bind`, `udp.send`, and `udp.receive` denies
UDP while allowing selected TCP operations. Destination IP, hostname, port,
DNS, and private-network rules require a typed NetworkPolicy enforced by the
Network frontend/provider. Audio capture versus playback similarly requires
separate operations and an AudioPolicy. Thread count and stack-byte limits use
resource reservations, while permissions such as thread creation remain a
ThreadService capability/policy decision.

## Deferred execution governance

The generic live-resource accounting foundation does not yet implement:

- Wasmtime fuel and epoch interruption
- CPU-time budgets, wall-clock deadlines, or cancellation
- automatic WebAssembly memory/table/stack accounting
- scheduler and execution-lane admission
- pending asynchronous-operation limits
- service-specific Network / GPU / Audio / Thread policies

Those are later service and execution-governance increments. They must use the
same hierarchical accounting semantics rather than inventing unrelated quota
systems.


## Phase 11 peer communication

The Router reserves separate inbound/outbound live call and byte resources
using InteropResources. Program-level reservations aggregate up to Realm and
Runtime; quotas can reject admission before cumulative caller/receiver budgets
are charged. The four leases roll back on failed admission and release on
completion, cancellation or operation destruction. See
[Cross-Program Interoperability](cross-program-interoperability.md).

## Phase 13 filesystem

Every virtual file/directory descriptor reserves one live unit at the command's
Instance scope, aggregating across its Program, Realm and Runtime. The command
also enforces `WasiCommandOptions::maxFileDescriptors`. A successful close
releases capacity immediately; failure to open rolls back; command teardown
releases remaining descriptors on exit or trap. Storage itself may persist
across commands through a shared provider, so its logical bytes and live-node
limits belong to the provider, not to the descriptor counter. Mount rights and
descriptor rights also apply. See [Filesystem Service + VFS](filesystem.md).
