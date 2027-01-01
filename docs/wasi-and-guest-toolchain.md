# Standard C++ Guest Toolchain and WASI

Phase 10 targets ordinary C/C++ source compiled for `wasm32-wasip1`, without
Nexus-specific code in the guest. The initial frontend is a deliberately
restricted WASI Preview 1 command ABI.

## Phase 10 increments

1. **10-A — Guest Toolchain & Command Bootstrap:** WASI SDK 34 integration,
   `_start` and exported memory validation, isolated command Store, exit code.
2. **10-B — Standard Streams:** stdin through StandardInputService and
   `fd_read`; stdout/stderr through OutputService and `fd_write`; descriptor
   metadata, close, seek behavior, and `proc_exit`.
3. **10-C — Arguments & Environment:** `args_sizes_get`, `args_get`,
   `environ_sizes_get`, and `environ_get`.
4. **10-D — ClockService:** `clock_time_get` and `clock_res_get`.
5. **10-E — RandomService:** `random_get`.
6. **10-F — Standard C++ Integration & Acceptance:** SDK-built guest using
   `std::cin` / `std::getline`, `std::cout` / `std::cerr`, arguments/environment,
   chrono and random facilities; WAT coverage, capability/policy tests, memory
   validation, EOF/partial-read tests, and static/shared regression suites.

Filesystem, sockets, polling/non-blocking I/O, process management, WASI
Component Model, shared-memory threading, and async WASI are explicitly outside
this phase. Standard input is synchronous; a host provider may block while
waiting for input. Readiness/polling is deferred to the Network + Poll phase.

WASI Preview 2 (0.2) and Preview 3 (0.3) are separate, versioned Component
Model frontends over the shared Nexus Service Core; they are not extensions of
the Preview 1 import table. Their WIT/Canonical ABI scope, native-async
requirements, dependencies, and independent acceptance gates are tracked in
the [WASI compatibility track](../ROADMAP.md#wasi-compatibility-track).

## Host setup

The host registers all Phase 10 contracts once at a Runtime scope:

```cpp
#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/WasiServices.hpp>
#include <nexuswasm/DefaultProviders.hpp>

#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>

using namespace nexus;

auto runtime = Runtime::Create();
auto root = runtime.Value().Services();
RegisterWasiServices(root.Value());

// Optional standard-library-backed defaults. This does not grant capabilities.
auto defaults = DefineDefaultProviders(root.Value());
```

Registration is not authorization. The host must grant capabilities separately.
`DefineDefaultProviders()` is optional; it preserves any Runtime provider that
was already defined and reports which defaults it installed or preserved.
Hosts that need a custom backend can continue to define providers directly as
shown below. The following custom-provider example is illustrative; error
handling is shortened for readability:

```cpp
OutputService::DefineProvider(root.Value(),
    [](const RequestContext&, OutputStream stream, const ServicePayload& bytes)
        -> Result<void>
    {
        auto& output = stream == OutputStream::Stdout ? std::cout : std::cerr;
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        return output ? Result<void>{} : Result<void>{
            Error{ ErrorCode::ServiceProviderFailed, "Output failed." }
        };
    });

auto input = std::make_shared<std::istringstream>("hello from host\n");
auto inputMutex = std::make_shared<std::mutex>();
StandardInputService::DefineProvider(root.Value(),
    [input, inputMutex](const RequestContext&, std::uint32_t maxBytes) -> Result<ServicePayload>
    {
        std::lock_guard<std::mutex> lock{ *inputMutex };
        ServicePayload bytes(maxBytes);
        input->read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(maxBytes));
        bytes.resize(static_cast<std::size_t>(input->gcount()));
        return bytes; // Empty payload after the final byte means EOF.
    });

ArgumentsService::DefineProvider(root.Value(),
    [](const RequestContext&) -> Result<std::vector<std::string>>
    {
        return std::vector<std::string>{ "guest-app", "--mode", "safe" };
    });

EnvironmentService::DefineProvider(root.Value(),
    [](const RequestContext&) -> Result<WasiEnvironment>
    {
        return WasiEnvironment{ { "APP_MODE", "safe" } };
    });

ClockService::DefineProvider(root.Value(),
    [](const RequestContext&, const WasiClockRequest& request) -> Result<std::uint64_t>
    {
        using namespace std::chrono;
        if (request.clock == WasiClockId::Realtime)
        {
            if (request.resolution)
            {
                return static_cast<std::uint64_t>(duration_cast<nanoseconds>(system_clock::duration{ 1 }).count());
            }
            return static_cast<std::uint64_t>(duration_cast<nanoseconds>(
                system_clock::now().time_since_epoch()).count());
        }
        if (request.clock == WasiClockId::Monotonic)
        {
            if (request.resolution)
            {
                return static_cast<std::uint64_t>(duration_cast<nanoseconds>(steady_clock::duration{ 1 }).count());
            }
            return static_cast<std::uint64_t>(duration_cast<nanoseconds>(
                steady_clock::now().time_since_epoch()).count());
        }
        return Error{ ErrorCode::InvalidServiceRequest, "Clock ID is unsupported." };
    });

RandomService::DefineProvider(root.Value(),
    [](const RequestContext&, std::uint32_t count) -> Result<ServicePayload>
    {
        // Production hosts should use their platform CSPRNG provider.
        std::random_device source;
        ServicePayload bytes(count);
        for (auto& byte : bytes)
        {
            byte = static_cast<std::uint8_t>(source());
        }
        return bytes;
    });
```

Each service needs its own explicit capability grant. For example:

```cpp
root.Value().SetCapability(StandardInputService::Id(), Capability::Granted,
    ServicePolicy{ { "stdin" }, 4, 1000 });
root.Value().SetCapability(OutputService::Id(), Capability::Granted,
    ServicePolicy{ { "stdout", "stderr" }, 64 * 1024, 1000 });
root.Value().SetCapability(ArgumentsService::Id(), Capability::Granted,
    ServicePolicy{ { "args_get", "args_sizes_get" }, 64, 16 });
root.Value().SetCapability(EnvironmentService::Id(), Capability::Granted,
    ServicePolicy{ { "environ_get", "environ_sizes_get" }, 64, 16 });
root.Value().SetCapability(ClockService::Id(), Capability::Granted,
    ServicePolicy{ { "clock_time_get", "clock_res_get" }, 32, 1000 });
root.Value().SetCapability(RandomService::Id(), Capability::Granted,
    ServicePolicy{ { "random_get" }, 16, 1000 });
```

A child Realm/Program/Instance can narrow these grants. A provider does not
implicitly grant permission. The service call quota is charged through the
existing Phase 09 root-to-origin accounting chain.

## Supported Preview 1 imports

Phases 13–13.5 extend the Phase 10 command runner with opt-in virtual filesystem
mounts, inherited scope bindings and native Windows/Linux providers. See [Filesystem Service + VFS](filesystem.md) for the full import list,
provider setup, rights, quotas, examples and limitations.

| Import | Status | Backend |
|---|---|---|
| `fd_write` | Implemented | OutputService (1/2), FileSystemService (mounted file) |
| `fd_fdstat_get` | Implemented | Virtual character-device or mounted descriptor metadata |
| `fd_close` | Implemented | Per-command stdio state or filesystem descriptor lease |
| `fd_seek` | Implemented | SPIPE for stdio; seek for authorized mounted files |
| `args_sizes_get` | Implemented | ArgumentsService |
| `args_get` | Implemented | ArgumentsService |
| `environ_sizes_get` | Implemented | EnvironmentService |
| `environ_get` | Implemented | EnvironmentService |
| `clock_time_get` | Implemented | ClockService |
| `clock_res_get` | Implemented | ClockService |
| `random_get` | Implemented | RandomService |
| `proc_exit` | Implemented | Command exit status |
| `fd_read` | Implemented | StandardInputService (0), FileSystemService (mounted file) |
| `fd_prestat_get` / `fd_prestat_dir_name` | Implemented | Explicit preopens; BADF when no descriptor exists |
| `fd_fdstat_set_flags` / `fd_filestat_get` | Implemented for mounted files/directories | Stdio remains denied |

Phase 13 also binds the filesystem imports listed in [the VFS coverage
table](filesystem.md#preview-1-import-coverage), including explicit NOTSUP
stubs for unsupported filesystem features. Other unknown imports are unresolved
and instantiation fails. This is not full WASI Preview 1 conformance: sockets,
polling, process signals, and `sched_yield` remain unimplemented.

## Service contracts

- `StandardInputService` exposes the semantic operation `stdin`. Its provider
  receives the maximum requested byte count and returns up to that many owned
  bytes. An empty payload means EOF. The frontend caps each read at 1 MiB;
  providers may impose a stricter host-specific limit. A terminal provider may
  block until input arrives or the stream closes; non-blocking readiness is not
  part of this phase.
- `OutputService` exposes the semantic operations `stdout` and `stderr`.
- `ArgumentsService` returns a host-selected vector of NUL-free argument strings.
- `EnvironmentService` returns host-selected name/value pairs; names cannot be
  empty, contain `=`, or contain NUL.
- `ClockService` receives a clock ID, requested precision, and whether the
  operation is a resolution query. The provider returns nanoseconds. The host
  decides which clock IDs are supported and how time is virtualized.
- `RandomService` receives a byte count and must return exactly that many
  bytes. NexusWasm does not silently seed a PRNG or select a host entropy source.

The frontend bounds collections to 1024 entries and 1 MiB of transferred
string/random/input/output data per operation. Guest pointer tables, strings,
Iovec arrays, timestamps, and source/destination ranges are validated before
access or provider dispatch. For `fd_read`, the complete iovec table and every
writable Guest range are snapshotted and validated before the input provider is
called; returned bytes are scattered across those validated buffers and
`nread` is written afterward. Invalid Guest pointers do not reach or charge the
provider. Data is copied through owned host buffers; providers never receive
raw Guest pointers.

Service errors are translated to WASI errno values. Capability, policy, quota,
missing-provider, and unavailable-service errors become `NOTCAPABLE`; malformed
service requests become `INVAL`; provider failures become `IO`.

## Command execution

`ExecutionDomain::RunWasiCommand(module)` validates the command entrypoint and
memory export, creates a fresh private Store and Linker, defines the supported
Preview 1 imports, instantiates the module, calls `_start`, and returns its
`proc_exit` code (or zero on normal return). A real Wasm trap remains a Nexus
error. The method holds the Program ExecutionDomain's synchronous execution
lease so it cannot overlap an incompatible operation on that Program.

The command Store is intentionally separate from the Program's ordinary
Store. This phase does not provide direct cross-Store Wasmtime references or
shared Guest memory.

## WASI SDK 34 build

The optional CMake test compiles `examples/wasi/guest/hello.cpp` using:

```text
--target=wasm32-wasip1
--sysroot=<WASI_SDK_ROOT>/share/wasi-sysroot
```

Set `NEXUSWASM_WASI_SDK_ROOT` to the SDK root when configuring CMake. The
normal host build remains possible without the SDK, but the SDK-backed Guest
acceptance test is required before Phase 10 can be marked complete.
