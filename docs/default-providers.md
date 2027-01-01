# Built-in Default Providers

Phase 10.5 adds optional, standard-library-backed providers for the existing
WASI Preview 1 semantic services. They are convenience backends, not implicit
permissions and not a requirement for using NexusWasm.

## Setup

Register the standard semantic services first, then opt in to defaults. The
filesystem default additionally registers its own v1 contract/frontend:

```cpp
#include <nexuswasm/DefaultProviders.hpp>
#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/WasiServices.hpp>

using namespace nexus;

auto runtime = Runtime::Create();
auto root = runtime.Value().Services();
RegisterWasiServices(root.Value());

auto report = DefineDefaultProviders(root.Value());
```

The helper is Runtime-scope only. It returns a `DefaultProviderReport` with one
entry per requested service:

- `Installed`: the Runtime had no provider and the default was installed.
- `PreservedExisting`: the Host had already installed a Runtime provider; it
  was kept unchanged.

The helper is idempotent. Calling it again reports existing providers as
`PreservedExisting`. A service can be omitted through its corresponding
`install...` option.

A Host that wants a custom Runtime default should define it before invoking the
helper:

```cpp
OutputService::DefineProvider(root.Value(), myOutputProvider);
auto defaults = DefineDefaultProviders(root.Value());
// OutputService is reported as PreservedExisting.
```

If the helper is called first, a later `DefineProvider()` at the same Runtime
scope reports a configuration conflict, as ordinary provider registration is
single-assignment. A custom Realm / Program / Instance provider can still
override the Runtime default through the existing nearest-provider precedence.

## Default behavior

| Service | Default provider behavior |
|---|---|
| StandardInput | Reads from `std::cin` by default, up to the requested byte count, stopping after newline or EOF. |
| Output | Writes stdout to `std::cout` and stderr to `std::cerr`, then flushes. |
| Arguments | Returns the explicitly supplied `DefaultProviderOptions::arguments`; empty by default. |
| Environment | Returns the explicitly supplied `DefaultProviderOptions::environment`; empty by default. |
| Clock | Supports realtime, monotonic, and process CPU clocks where the C runtime exposes them. Thread CPU time is not provided by the portable default. |
| Random | Uses `std::random_device` to produce bytes. The C++ standard does not guarantee that every implementation is backed by a cryptographically secure source. |
| FileSystem (13.5) | Bounded memory provider mounted at `/` at Runtime scope. Default 16 MiB storage / 4 MiB per file / 4096 nodes. No disk access and no implicit grant. |

No host command line or process environment is inherited automatically. This
avoids leaking ambient host configuration into a guest. Supply only the values
the guest should see.

For filesystem defaults, set `options.installFileSystem = false` to opt out or
customize `options.fileSystemLimits`. Configure a custom Runtime mount table via
`FileSystemService::Define` or block it via `FileSystemService::Disable` **before**
installing defaults; either is preserved. The nearest scope mount table is
selected when running a WASI command; see [Native FileSystem](native-filesystem.md).

## Stream injection

`DefaultProviderOptions` accepts non-owning stream pointers:

```cpp
std::istringstream input{ "hello from host\n" };
std::ostringstream output;
std::ostringstream error;

DefaultProviderOptions options;
options.standardInput = &input;
options.standardOutput = &output;
options.standardError = &error;
options.arguments = { "guest-app", "--mode", "safe" };
options.environment = { { "APP_MODE", "safe" } };

auto report = DefineDefaultProviders(root.Value(), std::move(options));
```

A null stream pointer selects the matching process standard stream. Injected
streams must outlive the Runtime providers that capture them. Default console
input uses a process-wide lock so multiple Runtime instances do not concurrently
consume the same `std::cin`. Output providers use one
process-wide lock to keep stdout/stderr writes serialized across Runtime
instances. Injected input streams use a per-provider lock; if a Host reuses the
same injected input stream across multiple Runtime instances, it must provide
external synchronization. The stdin implementation is synchronous and
line-oriented for interactive terminals; it may block waiting for input.
Readiness, non-blocking I/O, and polling remain separate work.

## Authorization remains explicit

`RegisterWasiServices()` registers service contracts and the Preview 1 frontend.
`DefineDefaultProviders()` installs provider mechanisms. Neither grants a
Capability. The Host must still configure each service at the Runtime scope,
and narrower child scopes may further restrict it:

```cpp
root.Value().SetCapability(
    OutputService::Id(),
    Capability::Granted,
    ServicePolicy{ { "stdout", "stderr" }, 64 * 1024, 1000 }
);
```

The default provider does not bypass operation allowlists, request/response
limits, call budgets, or hierarchical resource reservations. A custom provider
remains the correct choice for a game engine, GUI console, logging framework,
virtual terminal, deterministic test harness, or platform CSPRNG.
