# Security Model

NexusWasm should treat guest WebAssembly as untrusted.

## Core principles

### No raw native-pointer authority

Guest code should not receive unrestricted host pointers to native objects or host memory.

### Provider does not imply permission

A globally installed provider does not make that service available to every guest.

### Restrictive capability inheritance

Child scopes may narrow parent authority but not widen it.

### Hierarchical quotas

Phase 09 accounts dispatched service-call attempts across Runtime, Realm, Program and Instance scopes. The registry atomically checks and increments all ancestor counters; no provider runs when authority, policy or quota denies the request. This is cumulative call accounting, not yet live resource reservations or general resource governance.

### Typed opaque handles

Handles should carry enough identity/lifetime information to reject stale, cross-instance, or type-confused use.

### Validate untrusted command buffers

GPU/audio/input/command-transport packets should be treated as attacker-controlled guest memory.

Validate:

- opcode
- size
- offsets
- counts
- ownership
- resource type
- policy
- quotas

### Sensitive services default to deny

Examples include:

- microphone input
- input injection
- raw networking
- arbitrary mapped host resources

## Phase 09 host trust boundary

`ServiceScope` is a trusted host configuration/dispatch handle, not a guest
capability token. Guest ABI glue does not exist in this phase. A future frontend
must derive the origin from the actual execution context, decode and validate
untrusted guest data, and never accept a guest-supplied scope as authority.
The provider receives only a service-scoped context snapshot, not an unrestricted
Runtime. Custom codecs and providers remain trusted host code. Explicit scope
handles may outlive their Wasmtime wrappers; live revocation, provider unload
coordination and generation-checked guest handles are deferred. Do not retain
or export these host handles as guest credentials.

## Async lifetime safety

Pending operations must not keep dangling references to frontend stack objects or destroyed Instances.

## `NEXUS_WASM`

Inline Wasm remains sandboxed WebAssembly and may access only explicitly supplied imports/memories.

## Release hardening

Before release, the project roadmap includes fuzzing, sanitizers, stress testing, lifecycle testing, cache-collision testing, malformed-command testing, and quota-bypass testing.
