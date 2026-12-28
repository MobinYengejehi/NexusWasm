# Architecture

NexusWasm is intentionally split into three broad layers:

```text
Guest
  │
  ▼
Nexus frontends and runtime services
  │
  ▼
Wasmtime + platform backends
```

## Execution layer

Wasmtime remains responsible for WebAssembly compilation and execution.

NexusWasm builds a higher-level runtime on top of it rather than reimplementing a WebAssembly engine.

## Runtime layer

```text
Runtime
 └ Realm
    └ Program
       ├ Module Graph
       ├ Memory Model
       ├ Service Authority
       └ ExecutionDomains
```

## Host-service layer

Phase 09 implements the host-side foundation through explicit service identity, registered frontend IDs, policy, hierarchical call accounting, provider resolution, and service-scoped request contexts. Phase 10 adds a restricted WASI Preview 1 command frontend backed by StandardInput, Output, Arguments, Environment, Clock, and Random services. Providers and capability grants remain explicit host decisions. Phase 11 implements the Realm-scoped scalar baseline of Cross-Program Interoperability through typed Nexus dispatch, separate from same-Store Module Graph linking. Peer endpoint authority is independent of host-service capabilities; both use Phase 10.5 resource reservations. Phase 13 adds the governed Preview 1 filesystem baseline over explicit virtual mounts and a replaceable provider interface. Networking, polling and threading remain later phases.

```text
Frontend
   ↓
Service
   ↓
Capability/Policy
   ↓
Resource accounting
   ↓
Provider
```

## Provider replacement

Provider resolution supports scoped overrides (one explicit definition per service per scope in Phase 09):

```text
Runtime default
   ↓
Realm override
   ↓
Program override
   ↓
Instance override
```

The nearest explicit provider override wins.

Capability inheritance is different: child scopes may restrict parent authority but must not widen it.

## Async

Wasmtime-native async is treated as execution suspension/resumption, not as a generic thread pool.

```text
Wasm
 ↓
async host import
 ↓
Wasmtime suspends
 ↓
Host resumes later
```

## Command transport

Command transport is separate from async execution.

```text
Service          = what an operation means
CommandTransport = how work moves between threads
ExecutionLane    = where it must run
Wasmtime Async   = how Wasm suspends/resumes
```

This separation is important for GPU, audio, and future engine-specific integrations.

## Inline execution (Phase 12 baseline)

Host-authorized inline Wasm is lazily compiled once per Engine, instantiated
within the owning Store using explicitly bound memories, and exposed through
the guest's function table. The resolved pointer calls guest Wasm directly,
without a Host frontend dispatch on the hot path. The current cold resolver
requires synchronous execution. See [NEXUS_WASM](nexus-wasm-inline.md).

## Planned execution and distribution architecture

Guest threading requires [M:N scheduling](execution-scheduler.md), while
Host-native affinity belongs to [Host Executors](host-executors.md).
The [concurrency safety](concurrency-safety.md) contract protects Host
state and process boundaries independently of guest application correctness.
Existing single-owner interop and execution state must be synchronized or
redesigned for this future parallel model; no such support is implied by
Phase 12's Engine cache mutex.

The backend is private. The [C API and distribution](c-api-and-distribution.md)
milestone covers versioned C host bindings across all public features and
standalone shared/merged-static SDK artifacts.
