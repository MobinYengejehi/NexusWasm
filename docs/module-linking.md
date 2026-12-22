# Module Linking and Module Graph

NexusWasm models multiple WebAssembly modules as a dependency graph.

Example:

```text
math.wasm
    exports add

physics.wasm
    imports math.add
    exports step

app.wasm
    imports math.add
    imports physics.step
```

## Language-neutral modules

The `.wasm` binary and its import/export contract are language-neutral. A
Program can therefore combine modules produced by C, C++, Rust, Go, or other
WebAssembly-capable toolchains. The source languages do not need to match; the
resulting Wasm types, target features, calling convention, memory contract,
and any required WASI ABI must be compatible.

For cross-language calls, prefer a deliberately stable ABI such as a C ABI or
an explicitly specified Wasm-level interface. Do not assume that C++ exceptions,
Rust panics, language-specific object layouts, allocator state, or runtime
objects can cross module boundaries. If pointer-based data exchange is used,
both modules must refer to the same explicitly linked linear Memory and agree
on layout, ownership, and allocator rules. Otherwise exchange copied or
serialized values.

## Same-Store fast path

Within a compatible ExecutionDomain, direct function and standard memory
linking use normal Wasmtime/WebAssembly linking rather than an unnecessary
host RPC layer. The accepted Module Graph supports direct function imports and
standard non-shared memory32 imports. Memory imports produce ordinary
dependency edges and their declared types are checked before instantiation.

The current graph linker does not yet support tables, globals, or tags as
direct imported object kinds. This is an implementation boundary, not a
limitation of the WebAssembly binary format.

A Program can use this fast path for its modules only when those instances are
created in the same compatible ExecutionDomain / Store. One Program may own
multiple ExecutionDomains; different Stores are still different linking
boundaries.

## Cross-Program / Cross-Store behavior

A Wasmtime function, instance, or ordinary Memory object belonging to Store A
must not be passed directly into Store B. A Program boundary normally carries
a separate ExecutionDomain / Store, even when both Programs belong to the same
Realm.

Phase 11 implements the scalar baseline of Nexus-level Cross-Program dispatch
for multiple Programs within a Realm. It uses typed/versioned endpoint
contracts, explicit authority, resource accounting, and bounded owned scalar
values. Guest imports use native async entrypoints; async Module Graph
instantiation remains deferred. It is not a
cross-Store Wasmtime linker and does not expose raw guest pointers. See
[cross-program-interoperability.md](cross-program-interoperability.md).
