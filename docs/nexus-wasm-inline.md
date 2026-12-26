# NEXUS_WASM — Phase 12 baseline

NEXUS_WASM embeds raw WebAssembly instruction bodies in a C/C++ wasm32
guest, similar in purpose to inline assembly. It produces an ordinary
WebAssembly function pointer, not a native pointer or a host-call proxy.

## Guest API (WASI SDK 34 / clang wasm32)

```cpp
#include <nexuswasm/guest/InlineWasm.h>

using Add = int(*)(int, int);

Add add = NEXUS_WASM(Add,
    local.get 0
    local.get 1
    i32.add
);

int answer = add(20, 22); // 42
```

The C11 version uses an explicit ABI signature:

```c
typedef int (*Add)(int, int);
Add add = NEXUS_WASM_C(Add, "i:ii", local.get 0 local.get 1 i32.add);
```

The signature encoding is result followed by a colon and then parameters:
`i` = i32, `I` = i64, `f` = f32, `F` = f64, `v` = void (result only).
The C++ helper derives it from the function-pointer type. Wasm32 pointers
are i32 offsets; do not pass native pointers. Narrow integers, by-value
aggregates, varargs, references, vector types and multi-value results are not
supported by this SDK helper. A signature is at most 16 parameters.

Compile the guest for wasm32 (not native), exporting its linear memory and
growable function table. The clang/wasm-ld options are
`-Wl,--export-memory -Wl,--export-table -Wl,--growable-table`.
The SDK uses the versioned Core Wasm import
`nexus.inline.v1.resolve(i32,i32,i32,i32)->i32`. It passes two guest-memory
ranges (signature, body); the returned integer is a nonzero table index.
Examples: [C++](../examples/inline/guest/inline.cpp),
[C](../examples/inline/guest/inline.c).

## Host API and authority

Using an existing Program:

```cpp
auto& domain = program.MainDomain();

auto enabled = domain.EnableInlineWasm({32, 128}); // max definitions, max installed slots
// Check every Result before continuing.
auto defined = domain.DefineInlineWasm({
    "i:ii", "local.get 0 local.get 1 i32.add", {}
});

auto instance = domain.Instantiate(module);
```

The resolver import is absent by default. WAT is an exact allowlist: the
Host registers the signature and the instruction text produced by macro
stringification (tokens separated by spaces, not arbitrary formatted source).
A malicious guest cannot supply new code to the compiler, add a memory
binding, choose an extra service import, or modify a registered definition.
There is no Guest-owned registry or automatic allow-all option in this baseline.
Invalid, missing or unauthorized definitions trap at resolution; a bad
function-pointer type is also checked by WebAssembly call_indirect.

Domain-wide configuration is intentional: all modules within the same
Program Store with this import can resolve any registered definition. Do not
put mutually untrusted modules in the same authority domain. Fine-grained
per-Instance resolver authorization is a follow-on. Definitions and their
memory bindings are immutable for the Store lifetime; do not rely on
revocation of an already-distributed function pointer.

The normal Program Module Graph and direct synchronous ExecutionDomain
instantiation both support the resolver. For a memory-backed definition,
bind it after the memory-producing Instance exists, before calling the guest
export that resolves it. Start functions cannot resolve definitions that
have not been registered yet.

## Explicit multi-memory

An auxiliary function has no ambient memory by default. The Host may bind
up to eight previously instantiated memory exports in its own Store, in an
explicit order. For example, with two valid same-Store Instance handles:

```cpp
auto defined = domain.DefineInlineWasm({
    "i:ii",
    "local.get 0 i32.load $m0 local.get 1 i32.load $m1 i32.add",
    {
        {&first,  "memory"},
        {&second, "memory"}
    }
});
```

```cpp
using Read = int(*)(int, int);
Read read = NEXUS_WASM(Read,
    local.get 0 i32.load $m0
    local.get 1 i32.load $m1
    i32.add
);
int value = read(0, 0);
```

The names `$m0`, `$m1`, etc. refer to the ordered memory imports **inside the
auxiliary module**. The first can be normal C/C++ memory; the second can be an
additional authorized memory. The Host can instantiate a guest, bind its
own exported `memory` to an inline definition, then call a resolution export.
The Instance pointer is borrowed only while registering the definition;
Wasmtime owns the memory until Store destruction. No cross-Store memory
or native pointer is transferred. Only non-shared wasm32 memories with
standard 64KiB pages are supported. This does not yet implement SharedMemory,
Memory64, or general multi-memory Module Graph linking (Phases 15/26).

Memory writes, grows and reads have normal Wasm semantics and bounds checks.
Allowing a memory means granting the inline function authority over that
entire WebAssembly memory, not a restricted subrange.

## Cold and hot paths

```text
NEXUS_WASM(Type, body)
  -> checked, copied guest ranges
  -> exact Host-authorized definition in current Store
  -> Runtime/Engine compiled auxiliary-module cache (lazy)
  -> instantiate once for the definition's fixed Store memory bindings
  -> find an existing matching funcref slot in the caller's table
     or append a new slot (never overwrite a guest slot)
  -> return wasm32 function pointer

add(1, 2)
  -> call_indirect
  -> auxiliary guest Wasm function
```

Repeated resolution of the same key reuses the instantiated function, and
reuses a slot only when the caller's actual table still contains that
function. Different caller tables are handled independently; a table index
from another Store or a different table cannot be reused blindly. A guest
can mutate its own table, so function pointers obey ordinary guest
function-table lifetime and integrity rules.

Keep the resulting pointer in a guest variable (or initialize a guest-side
static once in a synchronous initialization step). Invoking the macro again
is a resolution, even if cached. Calling the returned pointer is an ordinary
`call_indirect`: no Host transition, hashing, cache lookup, or compilation.
The direct cold resolution cost is synchronous and may include JIT
compilation. Cache keys are the generated WAT text (signature, body, ordered
memory-import shape) scoped to the Runtime's Engine; Store-specific handles
are never put into that cache. Engine capacity is 256 compiled modules,
with no eviction in this baseline.

## Governance, lifetime and observability

- Default 32 definitions and 128 installed slots per ExecutionDomain;
  configurable within hard ceilings of 256 definitions and 4096 slots.
  Body/ABI length, memory import count and table indices are bounded.
- `InlineWasmResources::Definitions()` and `TableSlots()` use Phase 10.5
  hierarchical reservations at the Program scope and all ancestors. Host
  limits can be set using the usual `ServiceScope::SetResourceLimit`. Failed
  reservations or table growth release provisional units. Successful units
  remain reserved until Store teardown; dropping a wrapper is not sufficient
  to reclaim a live Wasmtime instance/table slot.
- Only generated type/import/function/export/code/custom sections are
  accepted; unexpected start, data, table, global and memory definition
  sections are rejected. Imports and the exact scalar export signature are
  inspected before instantiation.
- `GetInlineWasmStatistics()` exposes resolution attempts, compilations,
  compiled-cache hits, instantiations, instance-cache hits, table
  installations and table-cache hits. The counters are Domain-local and
  available only while its Store is idle. No statistics run on hot calls.
- Store operations obey the existing exclusive logical-owner contract.
  Different Stores may share the Engine cache, synchronized with a mutex.
  All acquired Wasmtime Store handles belong to that Store.

## Explicit baseline limitations / follow-on

Cold resolution **requires synchronous execution**. The resolver traps if
called in a native async future instead of attempting unsafe nested
synchronous instantiation. Already-resolved pure inline function pointers
can be used during async execution. Supporting cold resolution while the
Store is async-required needs a separate proven backend path. The current
fresh-Store WASI command runner does not enable this custom import.

The baseline does not provide generic guest-driven JIT of unapproved text,
multithreaded initialization, live revocation, per-instance ACLs, arbitrary
generated imports, unrestricted custom callbacks, or CPU interruption.
Arbitrary approved instruction bodies can still trap or run indefinitely;
Phase 21 execution budgets and interruption are required for adversarial
production use. No native host memory access is granted.

Acceptance: WAT integration, real C and C++ guests, scalar ABI and void,
compiled/instance/table cache behavior, zero additional resolver calls on
hot path, Module Graph, multi-memory, bounds/denial/quotas, cross-Store
rejection, async boundary and lifecycle tests. See CTest
`nexuswasm.inline_wasm`, `nexuswasm.inline_wasm_c` and
`nexuswasm.inline_wasm_cpp`.

Independent Store owners may resolve the same approved body concurrently:
the Engine cache serializes the first compilation and both Stores retain
their own instantiated functions. This is separate from guest threading.
A different Runtime must compile with its own Engine.
