# Services, Capabilities, Policies, Providers, and Frontends

Phase 09 introduced the host-side service foundation. The maintainer accepted
Debug Static and Debug Shared builds and all seven regression suites. Phase 10
registers StandardInputService, OutputService, ArgumentsService,
EnvironmentService, ClockService, and RandomService for a restricted WASI
Preview 1 frontend. Phase 13 adds explicit FileSystemService mounts and a
governed memory VFS. Network, polling, GPU, audio, and physical-device input
services remain deferred.

## StandardInputService

`StandardInputService` is the semantic host capability behind WASI Preview 1
`fd_read` on descriptor 0. Its provider receives a maximum byte count and
returns an owned byte payload no larger than that count. The frontend caps each
read at 1 MiB; providers may impose a stricter host-specific limit. A zero-length
payload means EOF. A provider for an interactive terminal may block until bytes
become available or the host closes the input stream. Non-blocking reads and
readiness polling are deferred to the Poll Service phase. Guest pointers never cross the
service boundary; the WASI frontend validates and snapshots every destination
iovec before provider dispatch, then scatters returned bytes into Guest memory.

The operation is named `stdin`, and registering the service does not grant it.
Hosts must install a provider and explicitly grant the capability, just like
other services.

## Service

A Service is the semantic identity of a host capability domain. `ServiceId`
is a strongly typed value whose canonical name is compared by content. A
`ServiceDefinition` declares its semantic contract version and operations.
Use globally namespaced service names (for example `myhost.echo`). Names and
operation IDs are case-sensitive, 1–128 ASCII characters from letters, digits,
`.` / `_` / `-`. Versions are nonzero. A Runtime registers a service once; a
conflicting definition is rejected. Each Runtime owns a separate registry.

The ID is not a type hash, RTTI object, vtable address, guest ABI version or
opaque Wasmtime object. It is stable by value across compatible C++ DLL/DSO
boundaries. It does not promise C++ ABI compatibility across different compiler,
standard-library or CRT versions. Build hosts and providers against the same
NexusWasm headers and compatible C++ ABI.

## Capability and Policy

Capability answers whether a scope has authority to use a service. Policy
narrows authorized operations and limits. Both are separate from the provider.

- The Runtime is default-denied; it must explicitly grant each service.
- An unspecified child entry inherits all restrictions of its ancestors.
- An explicit denial on any ancestor denies the request.
- Explicit child grants intersect all parent operation allowlists, request /
  response byte limits, and call limits. They never widen effective authority,
  even when configured with a broader local allowlist or a larger local limit.
- An empty allowed-operation list permits no operations. Request byte limits
  apply to the encoded semantic payload (not raw guest memory).

`ServicePolicy::maxCalls` is a cumulative dispatched-attempt budget. It is not a
concurrent-resource limit and is not refunded after a call completes.
`ServicePolicy::maxResponseBytes` bounds the owned payload returned by the
provider. An oversized response is rejected as `ServicePolicyDenied`; the
already-dispatched attempt remains charged.

A capability/policy entry is configured once per service per scope. The host
may add a previously absent restriction to a child; this affects future
requests and does not reset counters. Replacing/removing existing grants or
providers, live revocation, and cancellation of accepted requests are deferred.
A policy configured after previous inherited calls may have a limit smaller
than existing usage; future calls are then denied. Providers do not grant
capabilities implicitly.

## Provider

A Provider is the mechanism for a Service operation. `DefineProvider()` installs
one explicit callback for a service and its contract version. A callback can
be installed without granting access. The default provider is simply the
Runtime-scope binding; nearest explicit override wins in this order:

```text
Runtime default
   ↓
Realm override
   ↓
Program override
   ↓
Instance override
```

Phase 10.5 adds opt-in built-in defaults through
`DefineDefaultProviders(runtime, options)`. It installs standard-library-backed
providers only at the Runtime scope, preserves a Runtime provider that was
already defined, and returns a report with `Installed` / `PreservedExisting`
status for each requested service. It is idempotent and never grants
Capability. `RegisterWasiServices()` must still be called first. Hosts may
selectively disable defaults and may inject stream, argument, and environment
values. Ambient host arguments and environment variables are never inherited
implicitly. See [Default Providers](default-providers.md).

A custom provider defined before the helper at Runtime scope is preserved. If
the helper runs first, the ordinary single-assignment `DefineProvider()` at
that same scope returns a configuration conflict; a Realm / Program / Instance
provider can still override the Runtime default through nearest-provider
precedence. If no provider exists after successful authorization and quota
checking, dispatch returns `ServiceProviderNotFound` without charging any call.
No implicit fallbacks occur after a selected provider returns an error.

## Frontend and typed contracts

A Frontend translates an ABI/API into the semantic service contract. In Phase 09
`FrontendId` carries the frontend's name and nonzero ABI version; the Runtime
registers the accepted frontend IDs for each semantic service. The frontend
registration does not confer authority. Different frontend names/versions can
map to the same semantic contract. There is only one contract version per
service registration in this phase; mismatches are rejected rather than
silently converted.

```text
Host ABI adapter A, version 1 ─┐
Host ABI adapter B, version 7 ─┼→ semantic service, contract version 3
Guest ABI adapter            ─┘
```

`DefineTypedProvider<Contract>()` and `DispatchTyped<Contract>()` provide
strongly typed host adapters without exposing Wasmtime or requiring a global
switch on service types. A custom contract supplies nested `Request` and
`Response` types, `Id()`, `Version()`, and four explicit codec functions:

```cpp
static nexus::Result<nexus::ServicePayload> EncodeRequest(const Request&);
static nexus::Result<Request> DecodeRequest(const nexus::ServicePayload&);
static nexus::Result<nexus::ServicePayload> EncodeResponse(const Response&);
static nexus::Result<Response> DecodeResponse(const nexus::ServicePayload&);
```

Codecs must validate sizes and representation; do not copy object layout,
pointers or padding across a contract. The reference test uses explicit
little-endian integer encoding. The foundation uses owned byte vectors and
explicit conversion at this boundary, not a promise of zero-copy transport.
The reference Echo service and two independent host adapters live in
`tests/ServiceTests.cpp` and are not globally registered built-ins.
`DispatchTyped()` runs the trusted host request encoder before dispatch and
decodes the response afterward. Codec errors are returned as `Result` errors;
host-side encoder/response-decoder exceptions remain host exceptions. The
provider-side decoder, provider and response encoder run inside the dispatch
exception boundary. Phase 10 uses the registered WASI Preview 1 frontend for
OutputService, ArgumentsService, EnvironmentService, ClockService, and
RandomService. Each frontend operation dispatches under its own semantic
service identity, so host grants and quotas can differ by capability.

## RequestContext and ResourceAccount

The service dispatch pipeline (after trusted frontend decoding) is:

```text
Validate registered ServiceId, contract version, FrontendId, operation
    ↓
Check root grant, ancestor capabilities and intersected policies
    ↓
Check every ancestor's per-service call quota
    ↓
Resolve nearest provider
    ↓
Reserve one call atomically in every ancestor account
    ↓
Invoke provider outside registry lock
```

A provider receives `const RequestContext&` and `const ServicePayload&`.
Context contains the current semantic service/contract, frontend, operation,
origin scope ID, selected provider scope ID, effective policy and root-to-origin
account snapshots after reserving the request. It contains no Store, Realm,
Program, ServiceScope handle or unrelated service's authority. Scope identities
are process-local diagnostics within one loaded NexusWasm core; they are not
stable service identities or credentials.

`ResourceAccount` reports cumulative dispatched call attempts and a local
configured call ceiling. A missing child ceiling is represented by the maximum
`uint64_t`; it still consumes its ancestors' quota. A missing Runtime grant
has a zero ceiling. The effective policy's `maxCalls` is the minimum declared
ceiling, not remaining capacity; individual account snapshots show usage.
Concurrent calls from different Programs use one registry lock for all quota
checks and increments. A denied, unregistered, or missing-provider request
changes no counters. Once reserved, the attempt is charged even if provider
validation fails, it returns an error, or it throws. Provider exceptions become
`ServiceProviderFailed`; structured provider errors are preserved.

Service call accounting counts calls, not elapsed time, live memory,
descriptors, sockets or GPU resources. Phase 10.5 provides separate live
resource reservations and maximum response bytes. Phase 13 uses the live
reservation API for descriptors. Time-based rate limits and revocation remain
future work.

## Hierarchical resource reservations

Phase 10.5 adds generic live-resource accounting independently from
`ServicePolicy::maxCalls`. A host configures a `ResourceId` limit at any scope
with `SetResourceLimit()` and a service reserves units through
`ReserveResource()`. The returned move-only `ResourceReservation` releases the
units at every ancestor when reset or destroyed. All ancestor checks and
updates are atomic under the Runtime registry lock; the effective limit is the
minimum configured ancestor limit. `GetResourceUsage()` reports the
root-to-origin account snapshots and remaining capacity.

This is an accounting primitive, not automatic native-resource discovery.
Services must acquire a reservation before allocation and keep it alive until
the resource is actually released. Phase 13 implements this for virtual
filesystem descriptors (including preopens). Future Thread / Network / Audio /
GPU services will follow the same model. Service-specific permissions remain separate: for example, a future
NetworkService can deny UDP by omitting UDP operations from its allowlist, but
port, destination, DNS, and private-address rules require a typed
NetworkPolicy enforced by that service. See
[Resource Governance](resource-governance.md).

## Ownership and threading

```cpp
// In a host function returning nexus::Result<void>, with an existing Runtime.
auto root = runtime.Services();
if (!root)
{
    return root.GetError();
}

const nexus::ServiceId service{ "myhost.echo" };
const nexus::FrontendId frontend{ "myhost.api", 1 };

auto registration = root.Value().RegisterService({ service, 1, { "echo" } });
if (!registration)
{
    return registration.GetError();
}

auto binding = root.Value().RegisterFrontend(service, frontend);
if (!binding)
{
    return binding.GetError();
}

auto authority = root.Value().SetCapability(
    service,
    nexus::Capability::Granted,
    nexus::ServicePolicy{ { "echo" }, 64, 100 }
);
if (!authority)
{
    return authority.GetError();
}

return root.Value().DefineProvider(
    service,
    1,
    [](const nexus::RequestContext&, const nexus::ServicePayload& payload)
        -> nexus::Result<nexus::ServicePayload>
    {
        return payload;
    }
);
```

`Runtime::Services()`, `Realm::Services()`, `Program::Services()` and
`Instance::Services()` return `Result<ServiceScope>`. Child objects create
scope states automatically. Direct, graph and async instantiations receive
Instance scopes. Repeated `Program::GetInstance()` for one node returns
wrappers that share the same scope identity, provider configuration and quota.
Separate instances of the same compiled Module receive different scopes.
`Program::MainDomain()` carries the Program scope; the execution lane itself
is not another authority level.

A `ServiceScope` is a copyable, trusted host-side handle. Copies share state;
children retain their ancestors and the registry. Standalone `CreateRoot()`
/ `CreateChild()` support host-only unit testing and external host composition.
Do not treat them as guest identity factories or expose a host handle as a
credential. The host may deliberately retain a scope and its providers after
native wrappers are destroyed; it does not retain or resurrect a Wasmtime
Store. A moved-from Runtime/Realm/Program/Instance (or expired Instance's
native domain) cannot yield a new scope handle. An explicitly retained scope
still dispatches trusted host calls by design. Compiled Modules retain the
engine, not the service registry.

The registry protects its own metadata/accounting across distinct host scopes,
not the Wasmtime Store. The provider is held by shared ownership during the
call and executes outside the lock. Providers can perform reentrant host
service dispatch, with each request charged independently. Providers themselves
must synchronize any shared mutable backend state and honor the host's thread
and Store ownership contract. Do not invoke Wasmtime synchronously through a
busy Store; existing Phase 07 execution guards remain authoritative. Do not
capture a strong reference to a scope that owns the callback (directly or
through descendants), since it can create an ownership cycle. Host-supplied
provider code, including its containing DLL/DSO, must remain loaded for the
lifetime of callbacks and retained scopes. Unloading/revocation protocols are
not implemented yet. Context and payload references are valid only for the
synchronous callback duration; copy any necessary snapshot for later use.

## Errors and extension points

The new errors distinguish invalid definitions, duplicate services/frontends,
unknown service/frontend, incompatible contract version, invalid operation or
payload, capability denial, policy denial, quota exhaustion, absent provider,
provider failure and configuration conflict. Existing error enumerator values
remain unchanged. Diagnostics identify the denied service and scope where
applicable; the WASI frontend translates errors into WASI errno values.

Phase 10 adds the first guest ABI adapter without changing Wasmtime's native
continuation ABI or Phase 08 memory linking. The five Preview 1 service
contracts and their host configuration are documented in
[WASI and guest toolchain](wasi-and-guest-toolchain.md). Provider cancellation,
live resource accounting, revocation and cross-process ABI stability remain
deferred.
