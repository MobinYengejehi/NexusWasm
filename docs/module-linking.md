# Module Linking and Module Graph

NexusWasm models multiple Wasm modules as a dependency graph.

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

Direct linking uses normal WebAssembly imports and exports.

## Same-Store fast path

Within a compatible ExecutionDomain, direct function and standard memory linking use normal Wasmtime/WebAssembly linking rather than an unnecessary host RPC layer. Phase 08 acceptance has been confirmed by the maintainer.

## Directly linkable object classes

WebAssembly imports/exports may include:

- functions
- memories
- tables
- globals

Phase 08 extends the existing function-only graph with direct non-shared memory32 imports using standard 64 KiB pages. Memory imports produce ordinary dependency edges, and their declared types are checked before instantiation. Tables, globals and tags remain unsupported direct import kinds. See [Memory Model](memory.md) for precise type compatibility, ownership and limitations.

## Cross-Store behavior

A Wasmtime function or ordinary Memory object belonging to Store A must not be passed directly into Store B.

Future cross-domain references will therefore be Nexus-level references/dispatchers, not fake cross-Store Wasmtime functions.
