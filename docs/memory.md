# Memory Model

Phase 08 introduces standard, same-Store memory import/export linking through
`Program::AddModule()` and `Program::Instantiate()`. The maintainer confirmed
the acceptance build and all five tests passed.

## Isolated memory

```text
Module A → Memory A
Module B → Memory B
```

Each instance that defines its own memory receives a separate WebAssembly
Memory object, including instances of the same compiled Module in one Store.
Separate Programs have separate Stores and do not implicitly share memory.
In wasm32, a C/C++ pointer is normally an offset into a particular linear memory.
An offset such as `0x1000` in Memory A does not identify the same bytes in Memory B.

## Shared address space

```text
Provider ─┐
Consumer A ┼→ same Memory object
Consumer B ┘
```

The host opts in by registering modules whose standard Wasm import declarations
refer to a provider's memory export. There is no global Program mode flag: a
single Program can contain independent memory objects and explicitly linked
memory groups. Existing function-only graphs retain their ordinary behavior.

Provider WAT:

```wat
(module (memory (export "memory") 2 4))
```

Consumer WAT:

```wat
(module
    (import "mem" "memory" (memory 1 5))
    (func (export "read") (param i32) (result i32)
        local.get 0
        i32.load))
```

Given compiled `provider` and `consumer` Modules and an existing Program:

```cpp
if (auto result = program.AddModule("consumer", consumer); !result)
    return result.GetError();
if (auto result = program.AddModule("mem", provider); !result)
    return result.GetError();
if (auto result = program.Instantiate(); !result)
    return result.GetError();
```

The snippet assumes an enclosing function returning `nexus::Result<void>` (or
another compatible Result). The graph orders the provider before its consumers
regardless of registration order. Wasmtime's instance publication binds the
same Store-owned memory object, not a byte copy or native pointer.

## Compatibility and failure semantics

For direct memory imports Phase 08 supports non-shared memory32 with 64 KiB
pages, and at most one memory import per module. The provider's declared minimum
must be greater than or equal to the consumer's declared minimum; if the
consumer declares a maximum, the provider must declare a maximum no greater
than it. With an unbounded consumer, either provider maximum is permitted.
Memory64, true shared memory, custom page sizes, and multiple imported memories
are rejected as `UnsupportedMemoryType` if they reach graph preflight.
Unsupported features may also be rejected by the engine at compile time.

`ImportMemoryTypeMismatch` identifies incompatible declared limits. Missing
symbols, wrong external kinds, duplicate namespaces, and dependency cycles
retain the existing structured errors. A graph export that collides with an
already registered async host binding is rejected before publication.

Preflight checks declared types, not mutable runtime memory sizes. This is
intentionally conservative: it does not accept a consumer merely because a
provider's start function might grow its memory enough to satisfy a higher
minimum, or a re-export might have stricter actual limits than its declaration.
Wasmtime remains authoritative during instantiation. Preflight errors preserve
the Building graph state. Native instantiation/publication failures are terminal
and are not rolled back; discard the failed Program. Start functions and data
segments can modify imported memory during activation.

These are direct-link restrictions, not a blanket validator for every local
memory declaration in an arbitrary Wasm module. Full multi-memory policy is
outside Phase 08.

## Growth, access, lifetime and Store guard

Guest `memory.grow` modifies the same shared address-space object for every
consumer. Wasmtime enforces the real provider's limits and bounds. Growth returns
its previous page count on success, or -1 on failure for memory32; out-of-bounds
loads/stores trap. New pages are zero-initialized. There is no public host
memory read/write/grow API or raw pointer/span in this phase. All guest access
uses existing `Instance::Call` or `CallAsync`, so the canonical Store execution
lease continues to apply. Graph registration alone is metadata-only; activation
and native linker mutation cannot proceed while a future owns the Store.

Memory belongs to the Store, not to the temporary C++ Module or Instance handle.
Instances retain the existing weak domain lifetime; after teardown calls fail
with `InvalidState`. No Store-bound handle crosses Store boundaries.

## Shared address space vs WebAssembly Shared Memory

These are intentionally different concepts.

- Same Memory object: multiple modules refer to one ordinary linear memory.
- WebAssembly Shared Memory: memory designed for concurrent agents/threads using atomics.

A shared address space is not permission separation between participating
modules. Each module with the import can access the entire memory within Wasm
bounds. Arbitrary separately linked C/C++ binaries do not automatically share
an ABI safely: stack pointers, heap allocators, TLS, static data, relocations and
initialization must be coordinated. Phase 08 uses focused WAT modules rather
than claiming an independent-binary C++ shared allocator or dynamic linker.

## Future advanced memory

Later phases add true shared memory, threading, custom linear-memory backends,
OS-backed shared regions, file-backed mappings, advanced multi-memory and
memory64.
