# Runtime Model

## Runtime

Global owner of the Wasmtime engine and runtime-wide infrastructure.

Implemented and planned responsibilities include:

- Wasmtime Engine/configuration
- global compiled-module caches
- Phase 09 service registry and root policy
- Phase 10.5 opt-in Runtime default providers and hierarchical resource reservations
- diagnostics
- platform services

## Realm

A lifecycle/security boundary that can restrict child Programs. Phase 09 creates a Realm service scope inheriting the Runtime scope.

Typical use cases include isolating multiple tenants, applications, plugins, or host-defined sandboxes.

## Program

A logical executable environment.

A Program may own or reference:

- module graph
- memory model
- service authority and cumulative call accounts (Phase 09)
- hierarchical live-resource accounts and RAII reservations (Phase 10.5)
- main execution domain
- worker execution domains
- modules produced by different programming-language toolchains, provided their Wasm ABI and linking contracts are compatible

## ExecutionDomain

An execution lane centered around a Wasmtime Store and the objects that belong to that Store.

Phase 09 associates the MainDomain with its Program service scope. Direct,
async and graph instantiation create distinct child Instance scopes. Repeated
graph lookup returns handles to the same scope. The service registry does not
own a Store or Wasmtime object. See [Services](services-capabilities-providers.md)
for explicit host-handle lifetime and threading rules.

Phase 10 adds a synchronous `RunWasiCommand()` operation to the MainDomain.
It acquires the existing execution lease, creates a fresh private command
Store and a child Instance service scope, runs `_start`, and destroys the
command Store before returning. It does not publish an Instance into the
ModuleGraph or share its memory with other modules. Program and ancestor
service-account counters persist across runs.

Direct Wasmtime objects such as functions and instances cannot be assumed to be
portable across Stores. These ownership constraints matter for direct module
linking, threads, async Store rules, `NEXUS_WASM` function tables, and Store-local
caches.

## Same-Program multi-language modules

A Program's Module Graph can contain WebAssembly modules compiled from different
source languages. Direct linking is possible when the modules are instantiated
inside the same compatible ExecutionDomain / Store and their Wasm import/export
signatures, memory contracts, target features, and ABI agree. The current graph
linker supports functions and standard non-shared memory32 imports; tables,
globals, and tags are not yet supported. A shared Store does not implicitly
make every module share the same linear Memory.

The Phase 10 standalone `RunWasiCommand()` path is intentionally different: it
creates a private command Store and does not add that command instance to the
Program Module Graph.

## Cross-Program interoperability

Separate Programs have separate Store ownership boundaries. Their Wasmtime
functions and memories cannot be linked or passed directly between Stores.
Phase 11 implements a Realm-scoped Nexus dispatcher for typed, versioned scalar
Program endpoints, with explicit caller/callee authority, bounded owned values,
resource accounting, and lifecycle-aware synchronous/asynchronous calls.
Program identities survive moves but do not retain the Program. Pending work
must be drained or dropped at shutdown; simultaneous OS-thread access to the
same Realm's interop router is unsupported.
The initial scope is multiple Programs within one Realm; cross-Realm calls are
not implicitly permitted. Direct shared-memory or zero-copy transport is a
separate future optimization, not an assumption of this interface.
