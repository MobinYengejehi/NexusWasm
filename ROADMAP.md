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

### 🚧 10 — Standard C++ Guest Toolchain + WASI Frontends

A normal C/C++ WASI Preview 1 command should run without Nexus-specific guest source changes. Phase 10 is deliberately split into increments so the first guest ABI surface is useful without prematurely pulling filesystem, networking, or threading into this milestone.

Target:

```cpp
std::cout << "hello\n";
```

must flow through Nexus OutputService while remaining standard C++ guest code. The same phase also supplies host-controlled arguments, environment, clocks, and random bytes through independent semantic services.

#### Phase 10 increments

- **10.1 — Guest Toolchain & Command Bootstrap:** WASI SDK integration, `wasm32-wasip1` build, `_start` validation, isolated command Store, and exit-code handling.
- **10.2 — OutputService & Standard Streams:** `fd_write`, `fd_fdstat_get`, `fd_close`, `fd_seek`, and `proc_exit`, with stdout/stderr routed through service authorization and providers.
- **10.3 — Arguments & Environment:** `args_sizes_get`, `args_get`, `environ_sizes_get`, and `environ_get`, backed by separate host-configurable ArgumentsService and EnvironmentService providers.
- **10.4 — ClockService:** `clock_time_get` and `clock_res_get`, with explicit clock IDs and host-provided nanosecond values.
- **10.5 — RandomService:** `random_get`, with host-supplied bytes and strict guest-memory and request-size validation.
- **10.6 — Standard C++ Integration & Acceptance:** ordinary C++ guest coverage for iostream, arguments/environment, chrono and random facilities where supported by the selected WASI SDK; static/shared builds, WAT tests, service-policy tests, and adversarial memory validation.

All service registration, provider selection, capability grants, policy restrictions, and call accounting remain host-controlled. Registration does not grant permission, and no ambient host environment, clock, entropy source, filesystem, or network is inherited implicitly.

**Explicitly outside Phase 10:** stdin, filesystem/path operations, sockets, polling, process spawning/signals, WASI Preview 2/3 Component Model, shared-memory threads, and async WASI. Filesystem and Network remain Phases 13 and 14; shared-memory and threading work remains Phases 15–17.

### ⏳ 11 — Cross-Program Interoperability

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

### ⏳ 12 — `NEXUS_WASM`

Add a low-level inline-WebAssembly escape hatch for C/C++ guests.

Primary goals:

- lazy compilation
- global compiled-module cache
- per-Store instantiated cache
- function-table integration
- zero host transition on resolved hot calls
- multi-memory access

---

## Host services

### ⏳ 13 — Filesystem Service + VFS

Support WASI filesystem frontends with replaceable providers and virtual mounts.

### ⏳ 14 — Network Service + Poll Service

Support standard networking with granular host policy and portable readiness/polling semantics.

### ⏳ 15 — Standard WebAssembly Shared Memory

Support true WebAssembly shared memory for concurrent worker execution and atomics.

### ⏳ 16 — Standard C++ Multithreading

Target ordinary C++ guest code:

```cpp
std::thread
std::mutex
std::condition_variable
std::atomic
thread_local
```

### ⏳ 17 — Command Transport + Execution Lanes

Create high-throughput internal queues and host-defined execution lanes for thread-affine services.

### ⏳ 18 — GPU Service

Portable GPU compute/rendering abstraction with replaceable providers, command batching, resource validation, multi-GPU support, and external resource sharing.

### ⏳ 19 — Audio Service

Microphone capture, output, device virtualization, ring-buffer transport, and optional mixing/resampling.

### ⏳ 20 — Input Service

Controlled keyboard, pointer, gamepad, and virtual input exposure with separate read/control authority.

---

## Governance and performance

### ⏳ 21 — Resource Governance / Scheduler / Interruption

Hierarchical quotas, execution budgets, cancellation, timeouts, fuel/epoch integration, and lifecycle cleanup.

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

### ⏳ 29 — API Stabilization + Packaging

Finalize public API shape and support normal CMake consumption:

```text
add_subdirectory
FetchContent
find_package(NexusWasm)
prebuilt packages
```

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
