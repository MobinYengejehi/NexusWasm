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

## Phase 10 WASI boundary

The command Store has only explicitly registered Preview 1 imports. Every
service dispatch uses the actual per-command Instance scope, not a
guest-supplied identity. The frontend validates guest iovec tables, argument
and environment pointer tables, string buffers, timestamps, random-byte
ranges, and output/input count pointers before memory access or provider dispatch.
String collections and individual transfers are bounded; input, output, and
random requests are capped at 1 MiB. Data is copied into owned host buffers,
and no raw guest pointer reaches a provider. Host-side capability/policy and
quota checks remain mandatory for StandardInput, Output, Arguments,
Environment, Clock, and Random. No blanket WASI linker, implicit host
environment, preopened directories, implicit host stdin, or network are exposed.
Standard input is available only when the host installs a provider and grants
its capability to the relevant scope.
The remaining CPU/memory/fuel limits and interruption mechanisms are future
resource-governance work; the current runner is not a production sandbox for
unbounded adversarial execution.

## Async lifetime safety

Pending operations must not keep dangling references to frontend stack objects or destroyed Instances.

## `NEXUS_WASM`

Inline Wasm remains sandboxed WebAssembly and may access only explicitly supplied imports/memories.

## Release hardening

Before release, the project roadmap includes fuzzing, sanitizers, stress testing, lifecycle testing, cache-collision testing, malformed-command testing, and quota-bypass testing.

## Built-in provider defaults

Phase 10.5's `DefineDefaultProviders()` is opt-in and Runtime-scope only. It
installs provider mechanisms but never grants Capability. Existing Runtime
providers are preserved, and child scopes can still install narrower overrides.
Default arguments and environment values are empty unless the Host supplies
snapshots; the process command line and environment are not inherited
implicitly. Hosts requiring a cryptographically guaranteed entropy source must
install a platform CSPRNG-backed RandomService provider.

## Resource reservations

Generic resource quotas are hierarchical and enforced by atomic RAII
reservations. A service must acquire and retain a reservation before it creates
a governed resource; a configured limit alone does not discover or intercept
native allocations. Service-specific policy (for example Network destination
and port restrictions, Audio capture permissions, or Thread stack limits) must
be enforced by the corresponding service backend in addition to generic
Capability checks and resource accounting.


### Cross-Program interoperability (Phase 11 baseline)

ProgramIdentity is a host-only, non-owning identity. Discovery does not grant
access. Both a callee's explicit caller allowlist and a host-created outbound
binding are required, and exact scalar contracts are checked on both sides.
Cross-Realm calls, forged/stale identities, incompatible types and overlapping
interop calls fail closed. The transport never dereferences guest pointers or
passes Store-owned objects between Stores. Resource quotas apply to both peers.
Cooperative deadlines are not fuel/epoch interruption; hosts must serialize
Realm interop operations and drop/drain pending calls on shutdown. See
[cross-program-interoperability.md](cross-program-interoperability.md) for
limits and lifecycle details.

## Phase 12 baseline and planned concurrency boundary

The inline resolver requires explicit Host authorization of exact snippets
and same-Store memory exports. It uses bounded inputs, an Engine-local
compiled cache, Store-local instances, and hierarchical definition/slot
reservations. Guest calls to resolved pointers stay in Wasm; they are not
checked by a Host policy callback on each invocation. See
[NEXUS_WASM](nexus-wasm-inline.md).

For future M:N threading, executor affinity, dependency diagnostics and
in-process failure containment, see [Concurrency Safety](concurrency-safety.md)
and [Host Executors](host-executors.md). Production interruption and true
shared-memory safety remain gated on their respective phases.

## Phases 13–13.5 filesystem boundary

Commands receive only explicitly configured or inherited virtual directories. Each filesystem
operation is dispatched through the command Instance's ServiceScope, then
checked against virtual descriptor rights and mount authority. Guest pointers
are validated and converted to owned data at the Preview 1 adapter. Virtual
descriptor leases are acquired before opening a file and released on close,
failed open or command teardown, including traps. The built-in memory provider
rejects parent traversal, absolute paths and ambiguous portable path syntax,
has no symlinks, and bounds logical bytes, nodes, file size and tree depth.

The provider interface is for trusted Host code. Built-in native Windows/Linux
backends use handle-relative operations and reject symlinks/reparse points,
cross-volume/mount traversal, hard-linked files and special objects; there is
no string-prefix sandbox. Route hooks execute as trusted Host code, before
strict normalization of the selected relative path. Descriptor rights only
narrow. A disabled ancestor blocks explicit command mounts as well.

The root must be selected by the Host and its disk namespace protected from
untrusted local processes or overlapping writable exports. Native providers
do not claim containment against a privileged external writer moving
already-open directories out of the granted tree or replacing the Host's
trusted mount namespace. Service restrictions are not a disk quota. See
[Native FileSystem](native-filesystem.md) for the threat model and limitations,
and [Filesystem Service + VFS](filesystem.md) for the WASI and service boundary.
