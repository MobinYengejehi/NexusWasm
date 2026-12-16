# Cross-Program Interoperability

**Status:** Planned — Phase 11. This document records the accepted architectural
scope; it does not claim that cross-Program dispatch is implemented.

## Purpose

Allow separate NexusWasm Programs to call explicitly exposed functionality in
one another without weakening their Store, memory, or capability boundaries.
The initial target is multiple Programs hosted by the same Realm.

This is different from ordinary Module Graph linking. Modules in one compatible
ExecutionDomain / Store can use native WebAssembly imports and exports. Separate
Programs have separate Store ownership and need a Nexus-level bridge.

## Why direct Wasmtime linking is not the solution

A Wasmtime `Func`, `Instance`, `Memory`, `Table`, or other Store-owned object is
bound to its Store. Passing such an object directly into another Store is not a
valid cross-Program interface. A shared Realm or shared Runtime does not erase
that ownership boundary.

Cross-Program Interoperability must therefore resolve a logical endpoint and
dispatch a request through NexusWasm, rather than trying to share Wasmtime
handles across Stores.

## Target model

```text
Realm
 ├── Program A
 │    └── ExecutionDomain A / Store A
 │         └── Guest module(s)
 │               │
 │               └── typed import / endpoint call
 │                         │
 │                         ▼
 │                Realm Program Router
 │                         │
 │                identity + contract lookup
 │                caller/callee authorization
 │                quota + payload validation
 │                         │
 │                         ▼
 └── Program B
      └── ExecutionDomain B / Store B
           └── exported endpoint / provider
```

## Design requirements

1. **Realm-scoped identity and discovery.** Programs need stable, non-guessable
   runtime identities and lifecycle-aware endpoint registration. Discovery is
   metadata, not permission.
2. **Typed, versioned contracts.** Calls must identify an endpoint and contract
   version. Request and response shapes must be validated before dispatch. The
   first implementation may use explicit Nexus codecs; a WIT-like schema or
   Component Model adapter can be evaluated separately rather than assumed.
3. **Two-sided authorization.** The caller must possess an explicit capability
   to invoke the target endpoint. The receiving Program must explicitly expose
   and authorize the endpoint. Provider presence never grants authority.
4. **Safe data transfer.** The baseline transport uses bounded, owned request
   and response payloads. No raw Guest pointer, native pointer, Wasmtime
   function, or Store-owned Memory handle crosses the boundary.
5. **Resource accounting.** Account for caller and receiver work, call budgets,
   payload sizes, and any queued/in-flight requests. A rejected request must
   not partially charge accounts.
6. **Execution semantics.** Define synchronous and asynchronous calls, queueing,
   cancellation, deadlines, reentrancy, cyclic calls, error propagation, and
   behavior when either Program is shutting down.
7. **Isolation.** The initial implementation is limited to Programs in the same
   Realm. Cross-Realm communication requires a separately designed and explicitly
   authorized broker; it is not enabled by default.

## Initial scope

- Multiple Programs within one Realm.
- Explicit exported endpoints and imported client bindings.
- Versioned typed request/response contracts.
- Bounded copy-based payload transport.
- Capability, policy, quota, and lifecycle enforcement.
- Synchronous and asynchronous call paths with clear Store execution rules.
- Tests for missing endpoints, version mismatch, denied authority, quota
  exhaustion, oversized payloads, stale identities, Program destruction,
  reentrancy, cyclic calls, cancellation, and provider failures.

## Explicit non-goals for the first implementation

- Passing Wasmtime objects directly between Stores.
- Implicitly sharing linear memory between Programs.
- Raw pointers or language-native object layouts as a public ABI.
- Unrestricted cross-Realm or cross-Runtime calls.
- Treating this mechanism as a replacement for same-Store Module Graph linking.
- Making zero-copy shared-memory transport a prerequisite. It may be explored
  later as a separately authorized transport backed by the memory architecture.

## Relationship to multi-language modules

A single Program may already contain C, C++, Rust, or other modules linked in
one compatible ExecutionDomain / Store. That path remains direct WebAssembly
linking and should not be routed through the Cross-Program dispatcher.

Cross-Program Interoperability is for a different boundary: two independent
Programs, each with its own Store, even if their modules were compiled from the
same language or different languages.
