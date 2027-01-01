# Filesystem Service + Virtual Filesystem (Phases 13–13.5)

Phase 13 introduces a portable, governed filesystem baseline for **WASI Preview
1 commands**. Guest programs use ordinary libc/C++ interfaces; the Host chooses
the mounted storage. There is no implicit access to the process working
directory, filesystem, native handles, or environment.

```text
Guest std::fstream / fopen / mkdir / stat
                  |
        WASI Preview 1 ABI adapter
       (checked wasm32 memory + copies)
                  |
             ServiceScope::Dispatch
     Runtime -> Realm -> Program -> command Instance
      capability / operation / request/response / calls
                  |
          command FileSystemSession
      mount rights / virtual fd rights / live quotas
                  |
            IFileSystemProvider
       /data -> MemoryFileSystem (built in)
       /assets -> custom engine VFS (Host supplied)
       /       -> NativeFileSystem (explicit disk root)
```

The runner uses a fresh private Store and command scope for each
`ExecutionDomain::RunWasiCommand`. Multiple commands can use the same provider
object, hence share storage intentionally; their virtual descriptors, cursors,
rights, flags, and preopen tables are never shared. The overload with no options inherits the nearest configured scope mount
table if discovery is authorized. Without configuration or authority it has
no mounts. See [Native FileSystem](native-filesystem.md) for scope rules.

## Host configuration

Registration is separate from Phase 10's `RegisterWasiServices`.
Phase 13.5 extends `DefineDefaultProviders` to register the filesystem contract
and install a bounded Runtime memory default, unless disabled in options or
already configured. It never mounts the Host disk or grants filesystem authority. Example (assume the Runtime, Program and compiled
Module already exist; the usual Phase 10 command services are configured):

```cpp
#include <nexuswasm/FileSystemService.hpp>

// Check errors from every setup operation.
auto rootResult = runtime.Services();
if (!rootResult) return rootResult.GetError();
const auto& root = rootResult.Value();

auto registered = nexus::FileSystemService::Register(root);
if (!registered) return registered.GetError();

auto grant = root.SetCapability(
    nexus::FileSystemService::Id(),
    nexus::Capability::Granted,
    nexus::ServicePolicy{
        nexus::FileSystemService::Operations(), // explicit full v1 allowlist
        2 * 1024 * 1024,                        // request bytes (wire header + data)
        10000,                                  // cumulative calls
        1024 * 1024                            // response bytes
    });
if (!grant) return grant.GetError();

auto programScope = program.Services();
if (!programScope) return programScope.GetError();
auto limit = programScope.Value().SetResourceLimit(
    nexus::FileSystemService::Descriptors(), 8);
if (!limit) return limit.GetError();

auto storage = nexus::CreateMemoryFileSystem({
    16 * 1024 * 1024, // logical bytes per provider
    4 * 1024 * 1024,  // bytes per file
    4096             // nodes, including root and unlinked live nodes
});
if (!storage) return storage.GetError();

nexus::WasiCommandOptions options;
options.maxFileDescriptors = 8;
options.mounts.push_back({
    "/data",
    storage.Value(),
    nexus::FileSystemMountRights{
        true,  // read
        true,  // write (includes resize/truncate)
        true,  // create
        true,  // remove
        true,  // rename
        true   // list entries
    }
});

return program.MainDomain().RunWasiCommand(module, options);
```

The default `FileSystemMountRights{}` permits read and list plus metadata/path
lookup; it denies writes, creation, deletion and rename. A separate mount can
expose a read-only asset provider. The Host can populate a memory provider
through its trusted interface before granting it to a Guest:

```cpp
auto rootNode = storage.Value()->Root();
if (!rootNode) return rootNode.GetError();
auto initial = storage.Value()->Open(rootNode.Value(), "hello.txt",
    nexus::FileSystemOpenOptions{true, true, false, false, true, true});
if (!initial) return initial.GetError();
auto write = storage.Value()->Write(initial.Value(), 0, {'h', 'i'}, false);
if (!write) return write.GetError();
```

These direct provider calls are **Host-authoritative operations**, not Guest
requests. They do not consume guest service-call quota or descriptors.

Normal guest code (WASI SDK, `wasm32-wasip1`):

```cpp
#include <fstream>
#include <string>

int main()
{
    std::ofstream out("/data/message.txt");
    if (!out) return 1;
    out << "Hello from WebAssembly";
    out.close();

    std::ifstream in("/data/message.txt");
    std::string message;
    std::getline(in, message);
    return message == "Hello from WebAssembly" ? 0 : 2;
}
```

See the actual SDK-built [filesystem guest](../examples/filesystem/guest/filesystem.cpp)
and the [Host integration tests](../tests/FileSystemTests.cpp).

## Layered authority and resource accounting

A Guest request needs **all** relevant authority:

1. The root must grant `nexus.filesystem`; every explicit descendant policy
   intersects the root grant. The existing ServiceScope governs operations,
   request/response bytes and cumulative dispatched calls. Denial prevents
   backend dispatch.
2. The command must have an explicit or inherited mount. Each mount sets coarse authority
   (read, write, create, remove, rename, list), independently of the policy.
3. Its directory and file descriptors carry monotonic rights. `path_open`
   validates requested base and inheriting rights against the directory
   descriptor; `fd_fdstat_set_rights` may only remove rights.
4. Descriptor creation must fit both the command cap and the hierarchical live
   resource limit for `FileSystemService::Descriptors()`
   (`nexus.filesystem.descriptors`). A preopen counts as one unit; stdin,
   stdout and stderr do not.
5. The backend enforces its own storage limits and path/handle invariants.

For example, with a cap of eight descriptors and one mount, seven additional
files/directories may be open simultaneously. Close releases one unit at every
ancestor; another file can then open. The next descriptor number is monotonically
allocated, not an alias of the closed handle. A failed open unwinds its lease;
normal return, proc_exit, trap and failed setup all destroy remaining descriptors.
If close itself is disallowed by policy or call budget, command teardown still
releases them. Two commands sharing the provider share its storage limit;
they do not share descriptor tables. Ancestor descriptor limits aggregate
across commands and other descendants.

`Operations()` returns the complete v1 service operation names:

```text
prestat open close fdstat set_rights set_flags
read write pread pwrite seek tell stat path_stat resize sync datasync
readdir mkdir unlink rmdir rename
```

**Important:** `open` also covers creation and truncation when requested via
open flags; mount rights and directory inheriting rights separately authorize
those effects. To make a mount read-only, set its mount rights accordingly
rather than relying only on removing the `write` operation. `open` with
creation requires create authority; truncation requires write authority.
`read` and `write` do not mean positional I/O permissions: `pread` and
`pwrite` separately require their service operation plus descriptor seek
and read/write rights. `prestat` covers both preopen name operations.

The private v1 service request is a little-endian 48-byte fixed overhead plus
owned path and data bytes. A single I/O transfer is capped at 1 MiB and 1024
iovecs; the actual allowed size also obeys effective ServicePolicy.
Fixed-size replies are budget-checked before changes to descriptors/storage;
reads may return fewer bytes than requested. Request accounting charges a
dispatched attempt, including a backend failure. Storage quotas count logical
bytes and live nodes, not exact allocator overhead, RSS or CPU time. Hard
execution interruption remains Phase 21.

## VFS and backend API

`IFileSystemProvider` is a trusted C++ Host interface, not a Guest ABI.
It accepts provider-owned `FileSystemNodePtr` identities and safe relative
paths, not raw Guest pointers or operating-system descriptors. Operations:

- `Root`, `Open`, `Stat`
- `Read`, `Write` (with atomic append placement), `Resize`, `Sync`
- `List`, `MakeDirectory`, `Remove`, `Rename`

A provider must return valid stable handles belonging to its own storage and
respect the directory handle's containment; metadata-only opens (neither
read nor write requested) must not mutate storage or require descriptor data
access. Retained handles must not be retargeted by rename/unlink. It must
return bounded reads/writes, bounded directory listings and consistent
metadata. `Write` reports actual bytes written and resulting end offset.
The Host must implement safe concurrency, lifetime, and native OS error
translation for custom providers. Exceptions thrown across the service
dispatch boundary are mapped to errors; this is not protection against
undefined behavior in Host C++ code. Providers are synchronous in this phase.
Future scheduler-aware storage should use async readiness/completion rather
than block a simulation/main thread.

The built-in memory provider uses locked shared storage, stable inode
identities, per-file byte arrays, sparse-gap zero fill, atomic append,
unlink-while-open, rename with replacement (subject to type and empty-directory
checks), and deterministic sorted directory iteration. File-size, logical
storage, node and absolute tree-depth bounds prevent unbounded growth
within one provider. Shrink releases retained vector capacity. Open unlinked
files continue consuming storage until the last handle is released. Directory
handles may not access removed directories. Directory cookies are indexes into
a fresh listing; concurrent mutations need not produce stable iteration.

- Max nodes: host-configured, at most 65,536 (default 4,096).
- Max logical storage: host-configured, at most 1 GiB (default 16 MiB).
- File size: host-configured, at most storage limit (default 4 MiB).
- Absolute tree depth: 128. Relative path: up to 4096 bytes, 128 components,
  at most 255 bytes per component.
- Max 64 mounts and 4096 virtual descriptors per command.

Guest mount names are unique canonical absolute names such as `/data`;
libc maps absolute application paths to a preopen + relative path.
The storage core never accepts an absolute relative-to-directory path. Parent
traversal (`..`), drive prefixes/colon, backslashes, embedded NUL and
invalid/overlong paths are rejected. A trusted pre-validation route hook may
consume custom alias syntax and return an approved relative path. The built-in
providers do not expose symbolic/hard links.
Cross-mount rename returns XDEV even when both mounts refer to the same
provider. Explicitly sharing a provider intentionally shares its storage.

## Preview 1 import coverage

| Guest import(s) | Support |
|---|---|
| `fd_prestat_get`, `fd_prestat_dir_name` | Explicit or inherited preopen discovery |
| `path_open`, `fd_close` | Open/create/exclusive/truncate/directory, close |
| `fd_read`, `fd_write`, `fd_pread`, `fd_pwrite` | Owned scatter/gather I/O; positional operations do not change cursor |
| `fd_seek`, `fd_tell` | Checked signed seek / independent cursor |
| `fd_fdstat_get`, `fd_fdstat_set_rights`, `fd_fdstat_set_flags` | File type, monotonic rights, APPEND and NONBLOCK flags |
| `fd_filestat_get`, `path_filestat_get`, `fd_filestat_set_size` | Type, inode, size, links; native timestamps/device (memory synthetic zero) |
| `fd_sync`, `fd_datasync` | Backend sync (memory no-op; native OS sync) |
| `fd_readdir` | Bounded directory data, index-based cookies |
| `path_create_directory`, `path_remove_directory`, `path_unlink_file`, `path_rename` | Governed modifications |

NONBLOCK is a supported metadata flag for this regular-file/directory subset;
it does not implement polling or make custom blocking providers asynchronous.
Only APPEND and NONBLOCK fd flags are accepted. Unsupported filesystem imports
are explicitly bound to NOTSUP: `fd_advise`, `fd_allocate`,
`fd_filestat_set_times`, `path_filestat_set_times`, `path_link`,
`path_symlink`, `path_readlink`, `fd_renumber`. Sockets, polling and other
unimplemented unrelated imports remain unresolved. No claim of full
Preview 1 conformance.

## Acceptance and follow-on work

The Phase 13 baseline includes SDK-built C++ fstream/stdio plus POSIX path,
directory and read-only mount tests and WAT-driven governance/adversarial tests.
The baseline was reviewed, applied and pushed by the maintainer. Phase 13.5
adds independent tests; Windows execution remains a maintainer acceptance gate.

Phase 13.5 adds built-in Windows/Linux native directory providers, scope-level
mount configuration and trusted alias/authorization hooks. See the dedicated
[Native FileSystem documentation](native-filesystem.md) for exact semantics,
API examples, platform requirements, security assumptions and limits.

Follow-on: more complete Preview 1 semantics (timestamp setters, allocation,
link policy, descriptor renumbering, stable directory snapshots if required),
async I/O/Poll scheduling, and WASI 0.2/0.3 frontends over the common service
core. The provider interface and resource identities are independent of
Wasmtime headers, Guest linear memory, and OS handles.
