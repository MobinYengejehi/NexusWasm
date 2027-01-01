# NexusWasm

> A portable, embeddable WebAssembly host runtime for C++ powered by Wasmtime.

NexusWasm is being built as a **general-purpose WebAssembly host runtime**, not as a thin wrapper around Wasmtime and not as a runtime tied to any specific game, engine, or application.

The goal is to provide a reusable runtime layer that combines:

- Wasmtime-based WebAssembly execution
- a structured Runtime / Realm / Program / ExecutionDomain model
- module graphs and direct WebAssembly linking
- multi-language modules within one Program and Realm-scoped scalar Cross-Program Interoperability
- native Wasmtime asynchronous execution
- standard C/C++ + WASI guest support
- a strongly typed Service / Capability / Policy / Provider architecture
- replaceable host-service implementations
- sandboxed filesystem and networking
- standard C++ threading on WebAssembly shared memory
- high-throughput command transport and execution lanes
- portable GPU, audio, and input services
- custom linear-memory backends and OS-backed mappings
- advanced multi-memory / memory64 support
- `NEXUS_WASM`, an inline-WebAssembly escape hatch for C/C++ guests

NexusWasm is designed so that applications, game engines, plugin systems, servers, and future adapters such as VMP / CitizenFX can embed the runtime without NexusWasm depending on those hosts.

---

## Project status

Current milestone: **Phase 13.5 active — Native FileSystem, hierarchical mounts and extensible path authorization**. The Phase 13 VFS baseline has been reviewed, applied and pushed by the maintainer. Phase 13.5 adds Windows/Linux native directory backends, inherited Runtime/Realm/Program/command Instance configuration, a bounded opt-in Runtime memory default, and custom virtual path routing/ACL hooks. Windows runtime acceptance is pending. Networking/polling is next (Phase 14).

| Phase / milestone | Status | Area |
|---|---:|---|
| 01 | ✅ | Development environment |
| 02 | ✅ | Repository + CMake infrastructure |
| 03 | ✅ | Wasmtime embedding |
| 04 | ✅ | Runtime / Module / Instance |
| 05 | ✅ | Realm / Program / ExecutionDomain |
| 06 | ✅ | Module Linking & Module Graph |
| 07 | ✅ | Wasmtime Native Async Execution |
| 08 | ✅ | Memory Models & Standard Memory Linking |
| 09 | ✅ | Service / Capability / Provider Foundation |
| 10 | ✅ | Standard C++ Guest Toolchain + WASI Preview 1 Frontends (maintainer-reported Debug acceptance) |
| 10.5 | ✅ | Built-in Default Providers + Advanced Capability / Resource Governance |
| 11 | ✅ | Cross-Program Interoperability (scalar baseline; maintainer accepted) |
| 12 | ✅ | `NEXUS_WASM` inline WebAssembly (baseline; maintainer reviewed and pushed) |
| 13 | ✅ | Filesystem Service + VFS (baseline reviewed and pushed) |
| 13.5 | 🚧 | Native FileSystem, hierarchical mounts and custom path routing/ACL (Windows acceptance pending) |
| 14 | ⏳ | Network Service + Poll Service |
| WASI 0.2 | ⏳ | Preview 2 Component Model frontend (cross-cutting compatibility milestone) |
| WASI 0.3 | ⏳ | Preview 3 native async Component Model frontend (cross-cutting compatibility milestone) |
| 15 | ⏳ | Standard WebAssembly Shared Memory |
| 16 | ⏳ | Standard C++ Multithreading + M:N scheduling foundation |
| 17 | ⏳ | Command Transport + Host Executors / Execution Lanes |
| 18 | ⏳ | GPU Service |
| 19 | ⏳ | Audio Service |
| 20 | ⏳ | Input Service |
| 21 | ⏳ | Execution Governance / Scheduler / Interruption |
| 22 | ⏳ | Compilation Cache + Performance |
| 23 | ⏳ | Custom Linear Memory Backend |
| 24 | ⏳ | OS Shared Memory Mapping |
| 25 | ⏳ | File-backed `mmap` |
| 26 | ⏳ | Advanced Multi-Memory + Memory64 |
| 27 | ⏳ | Cross-platform Hardening |
| 28 | ⏳ | Security / Fuzzing / Stress |
| 29 | ⏳ | API Stabilization + Comprehensive C API + Standalone SDK Packaging |
| 30 | ⏳ | Documentation |
| 31 | ⏳ | Examples / Tutorials |
| 32 | ⏳ | Release Candidate |

The roadmap is intentionally ambitious. A phase is considered complete only when its architecture, implementation, tests, ownership rules, error handling, and documentation are in a usable state.

See [ROADMAP.md](ROADMAP.md) for the complete plan.

---

## Design principles

### 1. Standard first

When C, C++, WebAssembly, or WASI already provide the right abstraction, NexusWasm should use it instead of replacing it with a proprietary API.

Examples:

```cpp
std::cout << "Hello from WebAssembly\n";
std::thread worker(...);
std::mutex mutex;
std::atomic<int> counter;
```

Nexus-specific guest APIs are reserved for features that do not have an appropriate standard equivalent, such as GPU access, audio devices, controlled input, mapped memory, host-engine extensions, and inline WebAssembly.

### 2. Wasmtime is the execution engine, NexusWasm is the host runtime

```text
Host Application
      │
      ▼
  NexusWasm
      │
      ▼
   Wasmtime
      │
      ▼
 WebAssembly
```

Wasmtime owns WebAssembly execution and compilation. NexusWasm owns the runtime model, host services, policies, provider resolution, resource accounting, host integration, and higher-level runtime facilities.

### 3. Host remains in control

A guest should only see resources explicitly exposed by the host.

This applies to:

- filesystem paths
- network access
- GPU adapters
- microphone/audio devices
- keyboard/mouse/gamepad input
- mapped memory
- host-engine objects

### 4. Providers are replaceable

A Nexus service can use a default implementation or a host-supplied implementation.

```text
Guest API / WASI Frontend
          │
          ▼
       Service
          │
     Policy Check
          │
          ▼
       Provider
      /        \
 Default      Host-defined
```

A game engine may, for example, provide its existing graphics device instead of allowing NexusWasm to create a second device.

### 5. No unsafe native-pointer leakage

Guests should receive typed opaque handles, WebAssembly pointers, or capability-scoped resources — not raw native pointers such as:

```text
ID3D12Resource*
VkDevice
HANDLE
int fd
```

---

## Runtime model

The intended runtime hierarchy is:

```text
Runtime
 └── Realm
      └── Program
           ├── Module Graph
           ├── Memory Model
           ├── Service Authority
           ├── Resource Accounts
           │
           ├── Main ExecutionDomain
           │    └── Wasmtime Store / Instances
           │
           └── Worker ExecutionDomains
                └── Wasmtime Stores / Instances
```

### Runtime

Owns global execution infrastructure such as the Wasmtime engine, global compiled-module caches, default providers, diagnostics, and platform-wide services.

### Realm

A logical isolation, security, and lifecycle boundary.

### Program

Represents one logical executable environment: module graph, memory model, service authority, resource accounting, and thread group.

### ExecutionDomain

Represents one Wasmtime execution lane, typically centered around one Store and the instances belonging to it.

See [docs/runtime-model.md](docs/runtime-model.md).

---

## Module linking

NexusWasm supports a real module graph rather than treating every Wasm module as an isolated black box.

Conceptually:

```text
math.wasm
  └── exports math.add

physics.wasm
  └── imports math.add

app.wasm
  ├── imports math.add
  └── imports physics.step
```

Direct WebAssembly linking is intended to remain a fast path inside a compatible ExecutionDomain / Store.

### Multi-language modules in one Program

A WebAssembly module is a language-neutral binary interface. One Program's
Module Graph can therefore contain modules produced by different toolchains:
for example, a C++ module can import an exported function from a Rust module,
and a C module can provide another dependency. They can be instantiated and
linked directly when they belong to the same compatible ExecutionDomain / Store
and their WebAssembly import/export types and ABI contracts match.

The current direct-linking implementation supports function imports/exports
and standard non-shared memory32 imports. Tables, globals, and tags are not yet
supported by the current graph linker. Sharing a Store does not automatically
share a linear Memory: memory sharing must be explicitly expressed through
compatible imports/exports. If modules exchange pointers, they must agree on
the exact memory, data layout, allocator/ownership rules, and calling ABI.
Otherwise, use copied or explicitly serialized data. Language-native exceptions,
allocator objects, and runtime-specific objects must not be assumed to cross a
language boundary safely.

The guest language is not the compatibility criterion; the generated Wasm
imports, exports, feature set, WASI ABI (when used), and data contract are.
For example, modules built by C++, Rust, and C can coexist without being
rewritten in one language. The standalone Phase 10 `RunWasiCommand()` path
currently creates a private command Store and is not automatically inserted
into this ordinary Program Module Graph.

### Cross-Program calls

A different Program has a different Store. Direct Wasmtime function or memory
linking across those Program boundaries is invalid. Phase 11 introduces a
Realm-scoped Nexus dispatcher with versioned scalar contracts, receiver
allowlists, explicit outbound bindings, call budgets and hierarchical live
resource leases. The Host can publish a Wasm export with
`Program::PublishExport()`, bind it using `Program::BindEndpoint()` and install a
normal Core Wasm import with `Program::DefineInteropImport()`. Guest imports
use the Phase 07 native async entrypoints; the callee may also suspend natively.
No Store object or raw pointer crosses the boundary.

Both sides have independent authority and restrictions; discovery alone does
not authorize a call. The initial implementation allows one in-flight interop
call per participating Program, rejects nested/cyclic calls, and supports
cooperative cancellation/deadlines rather than hard CPU interruption.

See [docs/module-linking.md](docs/module-linking.md) and
[docs/cross-program-interoperability.md](docs/cross-program-interoperability.md).

---

## Native asynchronous execution

NexusWasm now supports **Wasmtime-native asynchronous execution**.

This is not `std::async`, not Asyncify, and not a worker-thread trick. It wraps Wasmtime's own suspend/resume model.

Conceptual host usage:

```cpp
// Conceptual API; exact names may evolve while the project is pre-1.0.
auto call = instance.CallAsync<int>("expensive_operation", 42);

while (call.Poll() == AsyncPollStatus::Pending)
{
    DoOtherHostWork();
}

auto result = call.TakeResult();
```

Async host imports are intended to support flows such as:

```text
Wasm executes
    ↓
async host import
    ↓
Wasmtime suspends Wasm
    ↓
control returns to host
    ↓
I/O remains pending
    ↓
host polls later
    ↓
continuation completes
    ↓
Wasmtime resumes the same Wasm execution
```

The Store execution state is explicitly tracked so unsafe operations are rejected while an incompatible async execution is active.

See [docs/async-execution.md](docs/async-execution.md).

---

## Service / Capability / Provider foundation

Phase 09 adds the host-side service foundation. `Runtime::Services()`,
`Realm::Services()`, `Program::Services()` and `Instance::Services()` return
host-only `Result<ServiceScope>` handles. The registry uses explicit semantic
`ServiceId` names, separate contract versions and independently versioned
frontend IDs. Custom typed contracts use explicit request/response codecs.

Root authority is denied by default. Child policy intersects parent policy;
the nearest provider override never grants permission. The service dispatcher
reserves one call from every ancestor account before invoking a provider.
Provider callbacks receive service-specific context and execute outside the
registry lock. Phase 10 connects WASI Preview 1 standard input/output, arguments, environment, clocks, and random bytes to this foundation.

Service pipeline (Phase 10 adds the first restricted guest ABI frontend;
other guest frontends and service-specific resource models are later phases):

```text
                     Guest
                       │
                   Frontend
                       │
                    Service
                       │
        ┌──────────────┴──────────────┐
        ▼                             ▼
 Capability Resolver            Provider Resolver
        │                             │
        ▼                             ▼
 Effective Policy              Effective Provider
        │                             │
        └──────────────┬──────────────┘
                       ▼
                Authorization
                       │
                Resource Reserve
                       │
                       ▼
              Service RequestContext
                       │
                       ▼
                    Provider
```

The project intentionally separates:

```text
Service      != Provider
Provider     != Permission
Capability   != Service
Frontend     != Service
Policy       != Resource Usage
```

Phase 10 built-in WASI services are registered explicitly by the host:

```text
StandardInput
Output
Arguments
Environment
Clock
Random
```

Registration defines semantic contracts and the Preview 1 frontend; it does not install providers or grant capabilities. Phase 10.5 adds an explicit `DefineDefaultProviders()` helper for optional Runtime defaults; it preserves existing Runtime providers and still does not grant capabilities. The governed Filesystem service is provided in Phases 13–13.5. Future built-in services remain:

```text
Network
Poll
GPU
Audio
Input
```

A host will also be able to define custom services without modifying NexusWasm core.

See [docs/services-capabilities-providers.md](docs/services-capabilities-providers.md).

## Phase 10.5 — Built-in Default Providers + Advanced Capability / Resource Governance

Phase 10.5 adds opt-in, standard-library-backed defaults without weakening
Host control. After `RegisterWasiServices(root)`, a host may call
`DefineDefaultProviders(root, options)`. It installs defaults only at the
Runtime scope, preserves any Runtime provider already defined, and returns a
report identifying each installed or preserved provider. It never grants a
Capability. The host can still install a custom Runtime provider before the
helper, or override the Runtime default at Realm / Program / Instance scope.

The default helper covers standard input/output/error, explicit host-supplied
arguments and environment, realtime/monotonic/process CPU clocks, and a
`std::random_device`-backed random provider. It does not silently inherit the
host process environment or command line. Phase 13.5 adds an opt-in bounded
Runtime memory filesystem default to the same helper. Standard streams can be redirected
through non-owning `std::istream` / `std::ostream` pointers whose lifetimes
remain the Host's responsibility. Hosts requiring a guaranteed cryptographic
random source should provide their own platform CSPRNG-backed provider.

`ServicePolicy` now also bounds provider response bytes. Generic live-resource
governance uses `ResourceId`, hierarchical `SetResourceLimit()`, and move-only
RAII `ReserveResource()` leases. Limits aggregate at every ancestor and the
most restrictive configured limit wins. Filesystem already holds live descriptor reservations; future Thread, Network,
Audio and GPU services must hold reservations for the actual resource
lifetime; merely configuring a limit does not automatically track allocations.

```cpp
#include <nexuswasm/DefaultProviders.hpp>
#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/WasiServices.hpp>

using namespace nexus;

auto runtime = Runtime::Create();
auto rootResult = runtime.Value().Services();
auto& root = rootResult.Value();
RegisterWasiServices(root);
auto defaults = DefineDefaultProviders(root); // opt-in; no capabilities granted

auto realm = runtime.Value().CreateRealm();
auto realmServices = realm.Value().Services();
auto program = realm.Value().CreateProgram();
auto programServices = program.Value().Services();

const ResourceId workers{ "nexus.thread.concurrent" };
root.SetResourceLimit(workers, 16);
realmServices.Value().SetResourceLimit(workers, 4);
auto workerSlot = programServices.Value().ReserveResource(workers); // releases on destruction
```

See [Default Providers](docs/default-providers.md),
[Service / Capability / Provider](docs/services-capabilities-providers.md),
and [Resource Governance](docs/resource-governance.md).

---

## Standard C++ guest and WASI Preview 1

Phase 10 introduces `ExecutionDomain::RunWasiCommand()` for a standalone
`wasm32-wasip1` command with exported `memory` and `_start`. The command runs
in a fresh private Store, inherits the Program service scope and returns its
exit status. Its Preview 1 frontend routes standard operations through six
separate semantic services:

- `StandardInputService`: stdin (`fd_read`)
- `OutputService`: stdout and stderr (`fd_write`)
- `ArgumentsService`: command-line arguments
- `EnvironmentService`: environment entries
- `ClockService`: realtime and monotonic clock requests
- `RandomService`: host-supplied random bytes

The host must explicitly register these services, install providers, and
configure capabilities/policies. Registration does not grant authority and no
ambient host resources are inherited. Standard input is available only through
an explicitly installed provider and granted capability. Phase 13 extends the
command runner with an opt-in FileSystemService and virtual mounts (see below).
Networking, polling, process management and shared-memory threading are still
outside the implemented command ABI; Network is Phase 14 and shared-memory
and threading are Phases 15–17.

The optional WASI SDK 34 CMake test compiles an ordinary C++ guest. Set
`NEXUSWASM_WASI_SDK_ROOT` to the installed SDK root to enable it. See
[docs/wasi-and-guest-toolchain.md](docs/wasi-and-guest-toolchain.md) for the
increment plan, host API, supported import subset, and commands.

---

## Memory model

Phase 08 implements two graph-derived memory relationships (accepted by the maintainer):

```text
Isolated
SharedAddressSpace
```

### Isolated

```text
Module A → Memory A
Module B → Memory B
```

A pointer value from A has no automatic meaning in B.

### Shared address space

```text
Module A ─┐
Module B ─┼── same WebAssembly Memory object
Module C ─┘
```

Explicit standard memory imports resolve to the same Store-owned object, without copying. C/C++ pointer offsets can refer to the same bytes across participating modules when their ABI and memory layout are coordinated. Separate binaries do not automatically share an allocator, stack or static data layout safely. No public raw host pointer or cross-Store memory handle is introduced.

This is intentionally distinct from **WebAssembly Shared Memory**, which is required for concurrent threads and atomics.

See [docs/memory.md](docs/memory.md).

---

## `NEXUS_WASM` — inline WebAssembly escape hatch

`NEXUS_WASM` is an advanced low-level feature for C/C++ guests that need direct access to WebAssembly features not conveniently exposed by the compiler.

Guest usage (clang wasm32):

```cpp
#include <nexuswasm/guest/InlineWasm.h>

using Add = int(*)(int, int);

Add add = NEXUS_WASM(
    Add,

    local.get 0
    local.get 1
    i32.add
);

int value = add(20, 22);
```

The important property is that resolution happens once:

```text
first resolution
    ↓
generate tiny auxiliary Wasm module
    ↓
compile/cache
    ↓
instantiate in the same Store
    ↓
insert function into the guest's function table
    ↓
return the guest ABI function reference
```

After that, calls are ordinary WebAssembly indirect calls with **no Nexus host transition on the hot path**. Re-evaluating the macro itself performs another resolution; retain the resulting function pointer.

A major use case is multi-memory access from inline Wasm while normal C++ continues using memory 0. The Host explicitly opts in through `ExecutionDomain::EnableInlineWasm()` and registers exact signature/body and optional memory bindings with `DefineInlineWasm()`. No arbitrary guest-supplied compilation, implicit native memory, or cross-Store handle transfer is permitted. Hierarchical definition/table-slot quotas are enforced. The baseline uses synchronous cold resolution with ordinary wasm32 memories; the already-resolved function pointer works from a native async call as well.

C and C++ guests must export memory and a growable function table. See [the API, linker flags, examples and limitations](docs/nexus-wasm-inline.md).

---

## GPU service — planned

The GPU subsystem is intended to be a portable graphics/compute abstraction rather than a DirectX/Vulkan/OpenGL wrapper exposed directly to the guest.

```text
Guest
  ↓
Nexus GPU API
  ↓
GpuService
  ↓
IGpuProvider
  ├── D3D provider
  ├── Vulkan provider
  ├── OpenGL provider
  ├── Metal provider
  └── Engine-owned GPU provider
```

Conceptual API:

```cpp
// Conceptual API.
auto vs = device.CreateShader(vertexShaderDesc);
auto fs = device.CreateShader(fragmentShaderDesc);

auto pipeline = device.CreateGraphicsPipeline({
    .vertexShader = vs,
    .fragmentShader = fs,
    // vertex layout, bindings, depth/blend/raster state...
});

auto cmd = device.CreateCommandList();
cmd.BindPipeline(pipeline);
cmd.BindVertexBuffer(vertices);
cmd.BindTexture(0, 0, texture);
cmd.DrawIndexed(indexCount);

queue.Submit(cmd);
```

The provider translates the portable Nexus model to the actual backend.

A host game engine may expose its **existing graphics device** instead of creating a new one. This enables future zero-copy or low-copy interoperability with engine textures, buffers, render targets, and pipelines where the host backend allows it.

This also makes libraries such as RmlUi a strong future integration target: a custom RmlUi renderer can produce Nexus GPU commands while the host decides whether those commands run on D3D, Vulkan, OpenGL, Metal, or an engine-owned renderer.

See [docs/gpu.md](docs/gpu.md).

---

## Audio service — planned

The audio subsystem will support controlled input and output:

```text
Input:
- microphone
- optional loopback capture

Output:
- speakers/headphones
```

Bulk PCM data is intended to use shared ring buffers rather than one host transition per sample or tiny block.

Conceptually:

```cpp
// Conceptual API.
auto mic = audio.OpenInput(inputDesc);
auto speaker = audio.OpenOutput(outputDesc);

auto input = mic.AcquireReadBuffer();
auto output = speaker.AcquireWriteBuffer();

ProcessAudio(input.samples, output.samples);

speaker.Submit(output);
```

Microphone access will be capability-controlled and denied by default.

See [docs/audio.md](docs/audio.md).

---

## Input service — planned

NexusWasm will expose controlled input rather than unrestricted raw desktop access.

Planned device classes:

```text
Keyboard
Pointer / Mouse
Gamepad
Future: Touch / Pen
```

Reading input and injecting/controling input are separate authorities.

A host may expose only a virtual subset:

```text
W
A
S
D
Space
Left Mouse Button
```

while hiding every other physical device or input.

Conceptual API:

```cpp
// Conceptual API.
if (keyboard.IsDown(Key::W))
{
    MoveForward();
}

while (auto event = input.PollEvent())
{
    HandleInput(*event);
}
```

See [docs/input.md](docs/input.md).

---

## Filesystem and networking

Phases 13–13.5 add standard WASI Preview 1 file and directory operations over an
explicitly configured VFS. Each command has its own virtual descriptors,
per-mount and per-descriptor rights, and hierarchical live-descriptor limits.

```text
Runtime default     → bounded MemoryFileSystem (/)
  Realm override    → optional independent mount table
    Program         → NativeFileSystem(resource directory)
      Command       → optional explicit mounts, private descriptors
```

`DefineDefaultProviders` installs the optional root memory filesystem, not any
ambient disk access or capability. Define a native provider with
`NativeFileSystem::Create(absoluteHostDirectory)`; bind it with
`FileSystemService::Define(programScope, mounts)`. The closest configured scope
wins; `FileSystemService::Disable` blocks inherited and explicit command mounts
below that scope. Capabilities still must be granted by the Host.

Mount rights default to read-only. Subclass `NativeFileSystem` to override
`ResolvePath` and `AuthorizePath` for explicitly authorized aliases, e.g.
`:accounts/meta.xml`, while keeping the platform storage implementation final.
See [Filesystem Service + VFS](docs/filesystem.md) and
[Native FileSystem](docs/native-filesystem.md) for examples and the threat model.
Native I/O is synchronous in this phase; no claim of full WASI conformance.

Networking remains planned for Phase 14.

Network example:

```text
guest connect("service.internal")
        ↓
NetworkService
        ↓
custom host provider
        ↓
internal service transport
```

No guest code change is required simply because the backend changes.

See [docs/filesystem.md](docs/filesystem.md) and [docs/networking.md](docs/networking.md).

---

## Standard C++ threading — planned

The goal is for the guest to write normal C++:

```cpp
static std::atomic<int> counter = 0;

std::thread worker([]
{
    ++counter;
});

worker.join();
```

Internally, NexusWasm will map the supported WebAssembly/WASI threading ABI onto appropriate execution contexts/Stores sharing authorized WebAssembly SharedMemory. The required scheduler model is **M:N**: multiple logical guest threads can run on one or several Host-authorized native workers. Guest thread creation is independent of native worker creation. Host controls worker count, per-Program concurrency, affinity, readiness queues, and hierarchical live-thread quotas. Guest I/O, synchronization and Host Executor waits must release native worker capacity without violating Store ownership. Backend migration, atomic wait behavior and resumable time slicing require feasibility tests; they are not implemented yet.

See [threading](docs/threading.md), [M:N execution scheduler](docs/execution-scheduler.md), [guest threading](docs/guest-threading.md), and [concurrency safety](docs/concurrency-safety.md).

---

## Command transport and Host Executors — planned

Some host operations must execute on a specific host thread or context. Host-defined Executors perform these operations on the correct native context; the guest scheduler suspends only the requesting guest context and resumes it on owned completion. In an MTA adapter, native game functions and Lua state stay on the main thread. The executor must not block waiting for a guest that needs its own queue. Validate capabilities, generation-checked handles, owned payloads and object lifetime before native dispatch; guest application races remain the developer's responsibility. The core stays host-engine independent. See [Host Executors](docs/host-executors.md).

Examples:

```text
GPU → render lane
Audio control → audio lane
Game natives → game/native lane
Physics → physics lane
```

NexusWasm will provide a generic internal transport, but guest-facing APIs remain domain-specific.

```text
Service != CommandTransport != ExecutionLane != Wasmtime Async
```

A future host adapter may expose something like:

```cpp
// Example of a host-specific extension, not Nexus Core.
cfx::ExecuteInNativeThread([]
{
    cfx::native::SomeNativeCall();
});
```

The underlying transport can safely route the operation to the required host execution lane.

See [docs/command-transport.md](docs/command-transport.md).

---

## Security model

NexusWasm assumes guest modules may be untrusted.

Core rules include:

- no unrestricted native-pointer exposure
- capability-based authority
- provider does not imply permission
- parent scopes cannot be widened by children
- hierarchical resource quotas
- typed opaque handles
- stale-handle protection
- validated command streams
- explicit memory-sharing rights
- default-denied sensitive capabilities
- fuzzing and adversarial testing before release

See [docs/security.md](docs/security.md).

---

## Long-term host integration

NexusWasm itself remains host-agnostic.

Future adapters can be thin layers:

```text
CitizenFX / VMP Adapter
        │
        ├── lifecycle integration
        ├── host-specific services
        ├── native invocation
        ├── render integration
        ├── input/audio bridges
        └── engine-specific resources
        │
        ▼
     NexusWasm
        │
        ▼
      Wasmtime
```

Formal VMP/CitizenFX integration is intentionally postponed until NexusWasm itself is release-ready.

---

## API stability

NexusWasm is currently pre-1.0.

Examples in this README that describe unfinished phases are explicitly **conceptual target APIs**. They document design intent and may change before stabilization.

Implemented APIs should always be treated as authoritative according to the repository source and current generated documentation.

---

## Documentation map

- [Architecture](docs/architecture.md)
- [Runtime model](docs/runtime-model.md)
- [Module linking](docs/module-linking.md)
- [Cross-Program Interoperability](docs/cross-program-interoperability.md)
- [Async execution](docs/async-execution.md)
- [Services / Capabilities / Providers](docs/services-capabilities-providers.md)
- [Memory](docs/memory.md)
- [WASI and guest toolchain](docs/wasi-and-guest-toolchain.md)
- [Filesystem](docs/filesystem.md)
- [Networking](docs/networking.md)
- [Threading](docs/threading.md)
- [M:N Execution Scheduler](docs/execution-scheduler.md)
- [Guest Threading](docs/guest-threading.md)
- [Host Executors](docs/host-executors.md)
- [Concurrency Safety](docs/concurrency-safety.md)
- [C API and standalone SDK distribution](docs/c-api-and-distribution.md)
- [Command transport](docs/command-transport.md)
- [NEXUS_WASM](docs/nexus-wasm-inline.md)
- [GPU](docs/gpu.md)
- [Audio](docs/audio.md)
- [Input](docs/input.md)
- [Resource governance](docs/resource-governance.md)
- [Security](docs/security.md)
- [Roadmap](ROADMAP.md)

---

## Release API and distribution — planned

A comprehensive versioned C host API will cover all NexusWasm public
subsystems alongside C++. The final SDK must hide Wasmtime and other
private third-party dependencies, deliver a standalone NexusWasm shared
library (plus the platform import library where required) or a genuinely
merged static archive, with no separate third-party runtime DLLs or SDKs
required by consumers. Normal OS/system runtime dependencies are permitted.
Current static/shared presets are not yet proof of that final contract.
See [C API and distribution requirements](docs/c-api-and-distribution.md).

## License

Copyright (c) 2026 MobinYengejehi. Apache License 2.0; see [LICENSE](LICENSE).
