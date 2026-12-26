# C API and standalone SDK distribution (planned)

## Public ABI

A release-ready NexusWasm SDK must expose a **C API covering every public
host subsystem**, alongside the existing C++ API. This is a Host ABI
and is distinct from guest WASI, Core Wasm imports and the NEXUS_WASM guest
header. ABI coverage includes Runtime/Realm/Program/Instance/Module,
ExecutionDomain, memory, imports and exports, async operations, interop,
services/providers/capabilities/governance, inline Wasm, networking,
filesystem, threading/scheduler, executors, and later services.

Use opaque handles, stable versioned exported symbols, explicit calling
conventions, fixed-width types, size/versioned configuration structs,
structured status/error and ownership/allocator rules. Define how C
callbacks, context pointers, finalizers and asynchronous completion are
retained and released; exceptions may never cross the C ABI. Document
borrowed versus owned handles, thread ownership, close/cancel behavior,
and lifetime constraints. Existing C++ APIs stay available. Tests must
include pure C compilation/linking, ABI version checks, ownership and error
paths, callbacks and async lifetimes in both shared and static consumers.
No Wasmtime type appears in the public C or C++ interface.

## Distribution contract

NexusWasm privately owns its backend choice. End users install/link
NexusWasm, not a separately installed Wasmtime SDK or a collection of
third-party runtime DLLs.

- Shared delivery: Windows NexusWasm.dll plus its import .lib;
  Linux libNexusWasm.so; macOS libNexusWasm.dylib. Link all redistributable
  third-party backend libraries, including Wasmtime, statically into the
  shared library where supported. Export only the intended Nexus API.
- Static delivery: one actual combined NexusWasm.lib or libNexusWasm.a,
  containing the required third-party object code. Linking NexusWasm
  against another static target in CMake alone does **not** merge the
  dependency archive. Implement platform-appropriate archive aggregation
  with duplicate-symbol and whole-archive/registration checks as needed.
- Package public headers, CMake config/import targets, licenses and
  third-party notices. Ordinary OS/system runtime libraries and ABI-required
  system dependencies are exceptions to the single-library policy. Define
  CRT/toolchain/runtime compatibility explicitly; no private dependency
  SDK or runtime DLL required from the consumer.
- Audit licenses before choosing or merging any third-party dependency.
  Retain all required upstream copyright, license and attribution notices.
  Do not hide security updates under the standalone distribution policy.

## Acceptance

Build an isolated native C and C++ consumer from a staged install with no
Wasmtime include/library paths, no backend SDK present, and no separate
third-party shared libraries in the application's directory. Verify static
and shared packages in Debug and Release for each supported platform.
Inspect dependency lists and exported symbols (dumpbin, readelf/ldd, otool
as applicable); inspect merged archive members and test actual linking,
not only CMake configure. Test versioned C ABI, SDK install, and runtime
loading. Include reproducible build metadata and third-party notices.

The current build can select static Wasmtime and static/shared NexusWasm,
but the final self-contained static archive, isolated SDK consumption and
comprehensive C ABI are **not implemented yet**. Phase 29 owns this
acceptance, supported by continuous public API reviews in preceding phases.
