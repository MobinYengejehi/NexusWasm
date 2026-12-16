# Standard C++ Guest Toolchain and WASI

Phase 10 targets ordinary C/C++ source compiled for `wasm32-wasip1`, without
Nexus-specific code in the guest. The initial frontend is a deliberately
restricted WASI Preview 1 command ABI.

## Phase 10 increments

1. **10.1 — Guest Toolchain & Command Bootstrap:** WASI SDK 34 integration,
   `_start` and exported memory validation, isolated command Store, exit code.
2. **10.2 — OutputService:** stdout/stderr, `fd_write`, `fd_fdstat_get`,
   `fd_close`, `fd_seek`, and `proc_exit`.
3. **10.3 — Arguments & Environment:** `args_sizes_get`, `args_get`,
   `environ_sizes_get`, and `environ_get`.
4. **10.4 — ClockService:** `clock_time_get` and `clock_res_get`.
5. **10.5 — RandomService:** `random_get`.
6. **10.6 — Standard C++ Integration & Acceptance:** SDK-built guest, WAT
   coverage, capability/policy tests, memory validation, and static/shared
   regression suites.

Filesystem, stdin, sockets, polling, process management, WASI Component Model,
shared-memory threading, and async WASI are explicitly outside this phase.

## Host setup

The host registers all Phase 10 contracts once at a Runtime scope:

```cpp
#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/WasiServices.hpp>

#include <chrono>
#include <iostream>
#include <random>

using namespace nexus;

auto runtime = Runtime::Create();
auto root = runtime.Value().Services();
RegisterWasiServices(root.Value());
```

Registration is not authorization. The host must install providers and grant
capabilities separately. The following is illustrative; error handling is
shortened for readability:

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

| Import | Status | Backend |
|---|---|---|
| `fd_write` | Implemented | OutputService |
| `fd_fdstat_get` | Implemented | Virtual character-device metadata |
| `fd_close` | Implemented | Per-command stdout/stderr state |
| `fd_seek` | Implemented as `SPIPE` for stdio | No seekable stream |
| `args_sizes_get` | Implemented | ArgumentsService |
| `args_get` | Implemented | ArgumentsService |
| `environ_sizes_get` | Implemented | EnvironmentService |
| `environ_get` | Implemented | EnvironmentService |
| `clock_time_get` | Implemented | ClockService |
| `clock_res_get` | Implemented | ClockService |
| `random_get` | Implemented | RandomService |
| `proc_exit` | Implemented | Command exit status |
| `fd_read` | Denied (`NOTCAPABLE`) | stdin is not exposed |
| `fd_prestat_get` / `fd_prestat_dir_name` | `BADF` | No preopened directory |
| `fd_fdstat_set_flags` / `fd_filestat_get` | Denied (`NOTCAPABLE`) | No mutable/file descriptor metadata |

Any other import is unresolved and instantiation fails. This is not a claim of
full WASI Preview 1 conformance. In particular, filesystem/path calls,
sockets, polling, process signals, and `sched_yield` are not implemented.

## Service contracts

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
string/random/output data per operation. Guest pointer tables, strings,
Iovec arrays, timestamps, and destination ranges are validated before access.
Data is copied into owned host buffers before provider dispatch; providers do
not receive raw Guest pointers.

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
