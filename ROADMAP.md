# NexusWasm Roadmap

This roadmap describes the current planned development order.

Legend:

- ✅ Complete
- 🚧 Current / active foundation
- ⏳ Planned

## Completed foundation

### ✅ 01 — Development Environment

Establish the supported compiler, CMake, platform SDK, Wasmtime, WASI SDK, and tooling environment.

### ✅ 02 — Repository + CMake

Create the standalone NexusWasm repository, library target, tests, install/export support, and clean package structure.

### ✅ 03 — Wasmtime Embedding

Embed Wasmtime through its C API and prove minimal compile / instantiate / call functionality without leaking Wasmtime types into the public architecture.

### ✅ 04 — Runtime / Module / Instance

Introduce the first public runtime objects and ownership model.

### ✅ 05 — Realm / Program / ExecutionDomain

Introduce logical isolation and execution boundaries.

### ✅ 06 — Module Linking & Module Graph

Support direct standard WebAssembly imports/exports between modules in a compatible execution domain and manage dependencies as a graph.

### ✅ 07 — Wasmtime Native Async Execution

Wrap Wasmtime's native async execution model, including asynchronous exported calls, polling, Store execution-state protection, and native async host imports.

---

## Runtime semantics

### ✅ 08 — Memory Models & Standard Memory Linking

Formalize isolated memories vs a shared address-space model using standard WebAssembly Memory objects. The maintainer accepted the Phase 08 build and all five regression suites.

Target:

```text
Isolated:
A → Memory A
B → Memory B

SharedAddressSpace:
A ─┐
B ─┼→ same Memory
C ─┘
```

### ✅ 09 — Service / Capability / Provider Foundation

Implement the central host-service architecture. The maintainer accepted Debug Static and Debug Shared builds and all seven regression suites in each configuration.

Target separation:

```text
Service      = semantic identity
Capability   = authority
Policy       = restrictions
Provider     = mechanism/backend
Frontend     = guest ABI/API entry
RequestContext = service-scoped request state
ResourceAccount = current usage
```

### ✅ 10 — Standard C++ Guest Toolchain + WASI Preview 1 Frontends

The maintainer reports all 11 Windows Debug CTest entries passing with Wasmtime
48 and WASI SDK 34, including the SDK-built standard C++ guest. Static/shared
and cross-platform acceptance remains part of broader hardening.

A normal C/C++ WASI Preview 1 command should run without Nexus-specific guest source changes. Phase 10 is deliberately split into increments so the first guest ABI surface is useful without prematurely pulling filesystem, networking, or threading into this milestone.

Target:

```cpp
std::cout << "hello\n";
std::string line;
std::getline(std::cin, line);
```

must flow through Nexus Standard Streams services while remaining standard C++ guest code. The same phase also supplies host-controlled arguments, environment, clocks, and random bytes through independent semantic services.

#### Phase 10 increments

- **10-A — Guest Toolchain & Command Bootstrap:** WASI SDK integration, `wasm32-wasip1` build, `_start` validation, isolated command Store, and exit-code handling.
- **10-B — Standard Streams:** `fd_read` and `fd_write`, `fd_fdstat_get`, `fd_close`, `fd_seek`, and `proc_exit`; stdin is backed by StandardInputService, while stdout/stderr are backed by OutputService. All three standard descriptors remain host-controlled.
- **10-C — Arguments & Environment:** `args_sizes_get`, `args_get`, `environ_sizes_get`, and `environ_get`, backed by separate host-configurable ArgumentsService and EnvironmentService providers.
- **10-D — ClockService:** `clock_time_get` and `clock_res_get`, with explicit clock IDs and host-provided nanosecond values.
- **10-E — RandomService:** `random_get`, with host-supplied bytes and strict guest-memory and request-size validation.
- **10-F — Standard C++ Integration & Acceptance:** ordinary C++ guest coverage for `std::cin` / `std::getline`, `std::cout` / `std::cerr`, arguments/environment, chrono and random facilities where supported by the selected WASI SDK; static/shared builds, WAT tests, service-policy tests, EOF/partial-read behavior, and adversarial memory validation.

All service registration, provider selection, capability grants, policy restrictions, and call accounting remain host-controlled. Registration does not grant permission, and no ambient host environment, clock, entropy source, filesystem, or network is inherited implicitly.

**Explicitly outside Phase 10:** filesystem/path operations, sockets, polling/non-blocking I/O, process spawning/signals, WASI Preview 2/3 Component Model, shared-memory threads, and async WASI. Standard input is included through a synchronous, host-provided `fd_read` path; blocking readiness and polling remain deferred. Filesystem and Network remain Phases 13 and 14; shared-memory and threading work remains Phases 15–17. Preview 2 and Preview 3 are tracked as separate compatibility milestones below, not as extensions to the Preview 1 command ABI.

### ✅ 10.5 — Built-in Default Providers + Advanced Capability / Resource Governance

The maintainer accepted all 12 Windows Debug CTest entries. This is a pre-Phase-11 host-readiness milestone. It does not replace the
semantic Service / Capability / Provider foundation and does not add implicit
host authority.

#### 10.5A — Optional Built-in Default Providers

- Add a Runtime-only `DefineDefaultProvider()` installation path.
- Preserve an existing Runtime provider and report `PreservedExisting`; never
  silently replace a host-defined provider.
- Add `DefineDefaultProviders()` for the Phase 10 WASI services, with per-service
  opt-outs and a structured install report.
- Provide standard stream defaults, explicit arguments/environment snapshots,
  portable realtime/monotonic/process CPU clocks, and a standard-library random
  source. Hosts may inject streams and values.
- Keep host process arguments/environment opt-in; do not inherit ambient values.
- Do not grant Capability or change ServicePolicy when installing a provider.

#### 10.5B — Bounded Service Responses

- Add `ServicePolicy::maxResponseBytes` and enforce it after provider execution.
- Intersect response limits across Runtime / Realm / Program / Instance scopes.
- Charge the dispatched call even when the provider violates its response bound.

#### 10.5C — Generic Hierarchical Resource Reservations

- Add namespaced `ResourceId` values and one-time per-scope resource limits.
- Add atomic ancestor checks and move-only RAII reservations.
- Aggregate every reservation at Runtime, Realm, Program, and Instance accounts.
- Use the minimum configured ancestor limit; children cannot widen parent limits.
- Provide root-to-origin usage snapshots and remaining-capacity reporting.
- Require future services to retain a lease for the actual resource lifetime.

#### 10.5D — Security and Acceptance

- Verify custom-provider preservation, idempotent default installation, selective
  defaults, and the absence of implicit Capability grants.
- Test stream routing, argument/environment snapshots, clock/random behavior,
  response-size enforcement, quota release, ancestor aggregation, and concurrent
  reservation races.
- Document which defaults are portable and where a Host should supply a custom
  provider (notably cryptographic randomness and platform-specific clocks).

**Explicitly deferred:** typed NetworkPolicy (destination/port/DNS rules),
AudioPolicy (capture/playback/device rules), ThreadPolicy (stack/scheduler/CPU
budgets), automatic resource discovery, Wasmtime fuel/epoch interruption,
cancellation, and live revocation. These require their respective service or
execution backends. A Network service can deny UDP by omitting UDP operations
from its allowlist, but destination and port restrictions must be enforced by
its own typed policy/provider.

### ✅ 11 — Cross-Program Interoperability (scalar baseline)

Enable controlled communication between separate Programs, initially within the same Realm. A Program owns one or more ExecutionDomains, and each ExecutionDomain is centered on its own Wasmtime Store. Wasmtime functions, memories, tables, and other Store-owned objects must not be passed directly between different Stores.

The initial design is a Nexus-level cross-Program dispatch layer, not a cross-Store Wasmtime linker.

Primary goals:

- Realm-scoped Program identity, discovery, endpoint registration, and lifecycle tracking.
- Versioned, typed contracts for Program-to-Program calls, with explicit import/export declarations.
- Capability and policy checks at both the calling and receiving Program boundaries; discovery must never imply permission.
- Safe, bounded payload transfer using owned values or serialized buffers; never pass raw guest pointers or Store-owned Wasmtime objects across the boundary.
- Synchronous and Wasmtime-compatible asynchronous dispatch, with explicit cancellation, timeout, failure, and shutdown behavior.
- Resource accounting for both the caller and callee, including payload limits and call budgets.
- Reentrancy, cyclic-call, stale-endpoint, Program-destruction, and adversarial-input tests.

Initial scope is multiple Programs within one Realm. Cross-Realm communication requires a separately authorized broker and is not implicitly enabled. Direct shared-memory or zero-copy transfer is not the baseline; it may be added later through an explicitly governed transport when the memory architecture supports it.

This phase is distinct from same-Program Module Graph linking. Same-Store modules continue to use normal WebAssembly imports/exports as the fast path; Cross-Program calls use Nexus dispatch because their Stores are isolated.

#### Phase 11 increments

- **11-A — Realm identity and endpoint registry:** implemented. Opaque live
  Program identities, host-only discovery, exact versioned scalar contracts,
  receiving caller allowlists and explicitly bound outbound ProgramLinks.
- **11-B — Bounded synchronous and asynchronous dispatch:** implemented for the
  scalar baseline. Four Phase 10.5 resource leases, two cumulative call budgets,
  strict scalar validation, fail-fast overlapping/nested calls, cancellation,
  cooperative deadlines, and stale identity detection.
- **11-C — Core Wasm scalar bridge:** implemented. Publish real Wasm exports,
  validate their signatures and Store ownership, and install conventional guest
  imports through the Phase 07 native async continuation API. Independent
  Stores support guest-to-guest calls and suspended callee cancellation.
- **11-D — Acceptance:** all 13 Linux Debug static/shared regression and
  integration tests pass; the Debug static UBSan run also passes all 13.
  Maintainer subsequently confirmed Phase 11 implementation and passing local tests (2026-12-22). The scalar baseline is accepted; expanded interoperability remains follow-on.
- **11-E — Expanded interoperability (follow-on):** owned serialized buffers
  and richer typed contracts, SDK/code generation, async Module Graph
  composition and coordinated nested/multiplexed dispatch. Hard interruption
  depends on Phase 21. Cross-Realm brokering, WIT/Canonical ABI and zero-copy
  transports remain separately gated.

The initial contracts use only i32/i64/f32/f64, up to 64 parameters and exactly
one result. This baseline does not provide automatic language object transfer,
general nested scheduling or immediate revocation. See
[Cross-Program Interoperability](docs/cross-program-interoperability.md).

### ✅ 12 — NEXUS_WASM (baseline)

Implement a low-level inline-WebAssembly escape hatch for C/C++ guests.

- **12-A — Core ABI and authorization:** implemented, opt-in
  `ExecutionDomain::EnableInlineWasm`, immutable exact Host-authorized
  signature/body definitions, C/C++ guest SDK and checked versioned import.
- **12-B — Lazy compilation and caches:** implemented, bounded Runtime
  Engine compiled cache and per-Store instantiated cache with explicit
  lifetime/ownership; hierarchical definition and table-slot quotas.
- **12-C — Hot call path:** implemented, append a funcref to the caller's
  growable table, return a wasm32 function pointer; ordinary call_indirect
  has no Host transition, cache lookup or compilation.
- **12-D — Multi-memory baseline:** implemented, ordered explicit non-shared
  wasm32 imports from same-Store Instance exports. No implicit memory or
  native pointers. General multi-memory/Memory64 remains Phase 26.
- **12-E — Acceptance:** all 16 Linux Debug static, Debug shared and
  Debug static UBSan tests pass with WASI SDK 34 (including real C/C++
  guests). Cache/hot-path verification, memory isolation and bounds,
  Module Graph, quotas and lifecycle are covered. The maintainer subsequently
  implemented, reviewed and pushed the Phase 12 baseline. The Windows
  shared/UBSan results were not independently verified.
- **12-F — Follow-on:** native-async cold resolution (the current resolver
  rejects calls under native async execution), custom WASI runner integration,
  per-Instance resolver authorization, optional vetted guest-driven dynamic
  compilation, cache eviction and advanced memory/threaded initialization.
  Production execution interruption is gated on Phase 21.

See [NEXUS_WASM](docs/nexus-wasm-inline.md).

---

## Host services

### ✅ 13 — Filesystem Service + VFS

Support WASI filesystem frontends with replaceable providers and virtual mounts.

- **13-A — Service and mount model:** implemented, opt-in versioned filesystem
  service and explicit command-local mounts over a trusted C++ backend interface.
- **13-B — Preview 1 filesystem baseline:** implemented, preopens, files and
  directories, open/close, scatter/gather and positional I/O, seek/tell,
  stat/resize/sync, listing, mkdir/unlink/rmdir/rename and descriptor rights.
- **13-C — Resource governance & isolation:** implemented, inherited service
  policies and call/byte budgets, coarse mount authority, monotonic descriptor
  rights, hierarchical live descriptor leases, bounded safe paths and no
  cross-mount rename. No ambient host filesystem or raw OS handles.
- **13-D — Built-in memory VFS:** implemented, stable node identities,
  unlink/rename lifecycle, atomic append, zero-filled growth, file/storage/node
  quotas and bounded tree depth. Custom engine VFS providers can implement the
  same trusted interface.
- **13-E — Acceptance:** provider, WAT and real WASI SDK C++ guest tests;
  maintainer reviewed, applied and pushed the baseline.
- **13-F — Follow-on:** native providers and scope inheritance move to Phase 13.5;
  fuller Preview 1 coverage, stable snapshots if needed, native-async I/O and
  WASI 0.2/0.3 remain separate follow-on work.

See [Filesystem Service + VFS](docs/filesystem.md).

### 🚧 13.5 — Native FileSystem + Hierarchical VFS + Extensible Path Policy

- Built-in native directory providers for Windows and Linux; explicit pre-opened
  roots, handle-relative traversal, fail-closed link/reparse/mount policy.
- Runtime's optional bounded memory default, nearest configured scope mount
  table (Runtime → Realm → Program → command Instance), explicit command
  overrides and ancestor disable barrier. No implicit capability.
- Extensible `NativeFileSystem::ResolvePath` / `AuthorizePath` hooks for
  resource-specific paths such as `:accounts/meta.xml`, caller-scope policies,
  one-hop approved provider routing and monotonic descriptor authority.
- Actual native metadata, persistent I/O, bounded file growth/listing, retained
  handles and serialized Nexus native operations. Total disk quotas and async
  disk I/O remain follow-on: use Host/OS storage quotas now.
- Real WASI SDK C++ guest, scope/ACL, path escape, link, descriptor lifecycle
  and concurrent append tests. Maintainer Windows runtime acceptance pending.
- No separate ExecutionDomain scope exists yet; it uses the Program scope.
  Ordinary module-graph instantiation is not a WASI command runner.

See [Native FileSystem](docs/native-filesystem.md) for API and security limits.

### ⏳ 14 — Network Service + Poll Service

Support standard networking with granular Host policy and portable readiness/polling semantics. Independently gate TCP, UDP, DNS, listening, TLS configuration and destination authority. Live socket limits reserve across scope ancestors and release after actual close/reaping, separately from request rate limits. Support the standard ABI and toolchain interfaces needed by portable guest networking/RPC libraries where available (gRPC compatibility is not automatic). Integrate nonblocking connect/recv/send/poll with the M:N scheduling/readiness architecture; avoid blocking a native worker.

---

## WASI compatibility track

WASI Preview 1, Preview 2, and Preview 3 are three distinct guest ABI generations. They must coexist as independently versioned frontends over one shared Nexus Service Core; Preview 2/3 must not be implemented by expanding the Preview 1 import table or by bypassing service authorization.

The shared core remains responsible for semantic service identity, capability checks, policy, provider selection, resource accounting, and host-controlled resource lifetimes. Each WASI generation owns its own ABI adapter, type validation, resource-handle rules, and conformance suite. The WASI specification version, guest toolchain/SDK target, and Wasmtime backend version must be tracked separately. As of this roadmap revision (2026-12-16), WASI 0.3 is the current stable release; WASI 0.2 remains a required compatibility target because existing toolchains and components may still use it.

### ⏳ WASI 0.2 — Component Model Frontend (Preview 2)

Implement the WASI 0.2 component-based ABI while retaining Preview 1 compatibility.

Primary goals:

- Component Model binary validation, instantiation, composition, and linking through the selected Wasmtime backend.
- WIT package, interface, world, and version resolution; stable contract pinning; and generated/bound interface metadata.
- Canonical ABI lift/lower for supported value types, strings, lists, records, variants, flags, tuples, results, resources, and handles.
- Component resource ownership, borrowing, drop/lifecycle rules, and safe mapping to Nexus typed opaque handles and service scopes.
- Versioned frontends for the selected stable WASI 0.2 interfaces, including CLI, clocks, random, I/O, filesystem, sockets, and HTTP as their underlying Nexus services become available.
- Explicit host authorization for every imported interface/resource. WIT declarations and component composition must never grant host capability by themselves.
- Compatibility and adapter tests for Preview 1 core modules and Preview 2 components without conflating their execution models.

**Dependencies:** the Phase 09 service foundation, Phase 10 Preview 1 baseline, and Component Model support in the Wasmtime backend. Full filesystem and socket interface coverage is gated on Phases 13 and 14 respectively. Preview 2's `wasi:io` pollable/stream model must use explicit readiness and resource-lifecycle semantics; it must not be approximated with blocking calls.

**Acceptance:** official Component Model/WASI validation and conformance fixtures; WIT type/world resolution; Canonical ABI round trips; component composition and resource lifecycle tests; capability/policy/quota denial tests; adversarial handle and memory tests; and a language/toolchain compatibility matrix. Preview 2 remains a supported compatibility target even though Preview 3 supersedes it.

### ⏳ WASI 0.3 — Native Async Component Frontend (Preview 3)

Implement the WASI 0.3 component ABI on top of Preview 2's Component Model foundation, while retaining Preview 1 and Preview 2 execution compatibility.

Primary goals:

- Canonical ABI support for `async func`, `future<T>`, and `stream<T>` with correct lift/lower, scheduling, and ownership semantics.
- Native asynchronous component imports/exports integrated with the completed Phase 07 Wasmtime-native async execution model; no `std::async`, Asyncify, or second ad-hoc scheduler.
- Readiness and wake-up propagation across composed component boundaries, including cancellation, backpressure, reentrancy, failure propagation, and shutdown.
- Preview 3 versions of standard I/O and HTTP interfaces, including byte streams for stdin/stdout/stderr and asynchronous HTTP handlers; do not model Preview 3 by wrapping Preview 2 `wasi:io` pollables.
- Async service-provider contracts that preserve Nexus capability checks, policy enforcement, resource accounting, and component resource lifetimes while operations are suspended.
- Coexistence tests proving that Preview 1 modules, Preview 2 components, and Preview 3 components can run under one Runtime without ABI confusion or authority leakage.

**Dependencies:** Preview 2 Component Model frontend, Phase 07 native async execution, and the relevant service backends (especially Phases 13–14 for filesystem/network interfaces). Native async is not equivalent to shared-memory threading or `std::thread` support.

**Incremental feature policy:** pin and test explicit WASI 0.3.x revisions. Features adopted after 0.3.0 (including `map<K, V>` and `implements`/`external-id` in 0.3.1, and cooperative-threading built-ins in 0.3.3) are enabled only when the corresponding Component Model feature gate, Wasmtime backend, toolchain support, and conformance tests are all available. Cooperative threading remains a separately gated follow-on increment after Phases 15–16 establish the required shared-memory/threading foundation; it does not become an implicit promise of standard C++ multithreading in Phase 16 or a prerequisite for the baseline Preview 3 native-async frontend.

**Acceptance:** official WASI 0.3 and Component Model fixtures; async Canonical ABI tests; `future`/`stream` completion, cancellation, backpressure, and cross-component wake-up tests; resource-lifetime and security tests; and per-language/toolchain conformance reporting. A passing Preview 2 suite does not imply Preview 3 conformance, and vice versa.

### WASI compatibility and toolchain policy

- Keep Preview 1 (`wasm32-wasip1`), Preview 2, and Preview 3 independently selectable and testable.
- Prefer native support from each language toolchain. Where a toolchain lacks a target, document that limitation rather than claiming support based only on runtime compatibility or an adapter.
- Pin WIT package versions, Component Model feature sets, SDK/toolchain versions, and Wasmtime versions in acceptance records.
- Run independent conformance, security, and regression suites for each ABI generation, plus cross-generation coexistence tests.
- Do not remove Preview 1 or Preview 2 merely because a newer preview is available; compatibility is an explicit product goal.
- Use the official [WASI releases](https://wasi.dev/releases), [WASI roadmap](https://wasi.dev/roadmap), [Component Model specification repository](https://github.com/WebAssembly/component-model), and [adopted Component Model feature record](https://github.com/WebAssembly/WASI/blob/main/docs/ComponentModelFeatures.md) as versioned sources of truth.

### ⏳ 15 — Standard WebAssembly Shared Memory

Support true WebAssembly shared memory for concurrent worker execution and atomics. Prove ABI-correct memory, stack, TLS and allocator sharing across separate execution contexts/Stores without cross-Store Wasmtime handles. Establish atomic wait/notify feasibility before Phase 16.

### ⏳ 16 — Standard C++ Multithreading + M:N Scheduling Foundation

Target ordinary C++ guest code:

```cpp
std::thread
std::mutex
std::condition_variable
std::atomic
thread_local
```

**Required architecture:** M logical guest threads on N Host-controlled native
workers, including M:1 and 1:1, externally driven scheduling or explicitly
configured native pools, separate thread/parallelism budgets, per-scope live
reservations, readiness queues, synchronization waits and safe Store ownership.
A guest std::thread must not automatically create a native worker. Prove
nonblocking atomic wait/notify or a supported ABI adapter; do not assume
arbitrary Wasmtime continuation migration, resumable fuel/epoch traps or
standard C++ ABI compatibility until tested.

See [Execution Scheduler](docs/execution-scheduler.md),
[Guest Threading](docs/guest-threading.md).

### ⏳ 17 — Command Transport + Host Executors / Execution Lanes

Create bounded internal queues and Host-defined executors for thread-affine
services. Guest operations suspend while the selected executor processes
owned requests (e.g. MTA game/Lua natives on the Host main thread).
Validate handle generation/lifetime and capability at execution, prevent
main-thread dependency cycles and lock-across-suspend, and return completion
to the requesting logical context. Support Host tick-driven executors
without implicit OS threads. See [Host Executors](docs/host-executors.md).

### ⏳ 18 — GPU Service

Portable GPU compute/rendering abstraction with replaceable providers, command batching, resource validation, multi-GPU support, and external resource sharing.

### ⏳ 19 — Audio Service

Microphone capture, output, device virtualization, ring-buffer transport, and optional mixing/resampling.

### ⏳ 20 — Input Service

Controlled keyboard, pointer, gamepad, and virtual input exposure with separate read/control authority.

---

## Governance and performance

### ⏳ 21 — Execution Governance / Scheduler / Interruption

Extend Phase 10.5's generic hierarchical resource reservations with Wasmtime
fuel/epoch integration, execution-time budgets, cancellation, deadlines,
scheduler admission, stack/memory/table accounting, pending async-operation
limits, and lifecycle cleanup. Service-specific quotas remain implemented by
the corresponding service backend and use the shared reservation primitives.
Harden the Phase 16 M:N scheduler: fairness, bounded admission/tick budgets,
safe cancellation and wakeup, worker affinity, and Host process protection.
Detect runtime-visible dependency cycles; optional guest debugging may
diagnose races/deadlocks, but the runtime cannot guarantee guest program
correctness. Do not terminate native threads or force-unlock guest mutexes.
Distinguish resumable scheduling from terminating interruption.
See [Concurrency Safety](docs/concurrency-safety.md).

### ⏳ 22 — Compilation Cache + Performance

Consolidate compiled-module caching and build reproducible benchmark suites.

---

## Advanced memory

### ⏳ 23 — Custom Linear Memory Backend

Use official Wasmtime custom-memory hooks to provide Nexus-controlled virtual memory behavior.

### ⏳ 24 — OS Shared Memory Mapping

Map explicitly authorized shared backing objects into Nexus-managed guest address spaces.

### ⏳ 25 — File-backed `mmap`

Provide portable emulated and, where safe, real OS-backed file mappings.

### ⏳ 26 — Advanced Multi-Memory + Memory64

Generalize multi-memory beyond the minimum required by `NEXUS_WASM` and investigate production-ready memory64 support.

---

## Release hardening

### ⏳ 27 — Cross-platform Hardening

Initial production targets:

- Windows x86_64
- Linux x86_64
- macOS arm64

Later targets may include Linux arm64 and Windows arm64.

### ⏳ 28 — Security / Fuzzing / Stress

Treat guest Wasm as malicious and fuzz parsers, frontends, command streams, mappings, service registries, and lifecycle edges.

### ⏳ 29 — API Stabilization + Comprehensive C API + Standalone SDK Packaging

Finalize public API shape and support normal CMake consumption:

```text
add_subdirectory
FetchContent
find_package(NexusWasm)
prebuilt packages
```

Provide a versioned C host API covering every public NexusWasm subsystem,
with opaque handles, stable ownership/allocator/error/callback rules,
no exceptions across the ABI, and pure C static/shared consumer tests.
Keep the C++ API and guest SDK separate.

Final standalone distribution: privately statically link Wasmtime and
other redistributable third-party dependencies into NexusWasm shared
artifacts and build a genuinely merged static archive. No separate
third-party runtime DLL/so/dylib, backend headers or SDK should be required
for the installed consumer; normal OS and toolchain runtime dependencies
are exceptions. Audit licensing/notices and exported symbols. Test isolated
installed C/C++ consumers without backend SDK presence, inspect dynamic
dependencies and merged archive contents. See
[C API and distribution](docs/c-api-and-distribution.md).

### ⏳ 30 — Documentation

Complete and source-review documentation for every public subsystem.

### ⏳ 31 — Examples / Tutorials

Provide small, buildable examples for all major use cases.

### ⏳ 32 — Release Candidate

Final CI, sanitizer, fuzzing, documentation, packaging, benchmark, license, and public-API review.

---

## After NexusWasm release readiness

Only after the standalone runtime is ready:

```text
NexusWasm release
      ↓
VMP adapter
      ↓
VMP PR
      ↓
CitizenFX / FiveM work later
```

The NexusWasm core must remain independent from GTA, RAGE, VMP, and CitizenFX.
