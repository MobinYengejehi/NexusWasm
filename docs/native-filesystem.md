# Native FileSystem and scope-level VFS (Phase 13.5)

## Runtime model

A Host can map a game resource to a Program and its own disk root. The filesystem
configuration belongs to the existing ServiceScope hierarchy. It does not create
another Runtime, Realm, Store or independent ExecutionDomain.

```text
Runtime scope     / → bounded MemoryFileSystem (optional default)
└── Realm scope   (inherits unless explicitly configured)
    ├── Program accounts   / → P:/server/resources/accounts
    │   └── WASI command Instance → private virtual fds
    └── Program inventory  / → P:/server/resources/inventory
        └── WASI command Instance → private virtual fds
```

`RunWasiCommand` creates a fresh command Instance scope and Store. In the
current architecture `ExecutionDomain` uses its Program's ServiceScope, not a
separate service scope. A configuration can be attached to a regular
`Instance::Services()` as well, but regular module-graph instantiation does
not yet install WASI command imports. The native filesystem frontend in this
phase is the existing standalone WASI Preview 1 command runner.

### Resolution rules

1. A `FileSystemService::Disable(scope)` on **any** ancestor is a barrier.
   An explicit command mount below it returns a capability error.
2. Nonempty `WasiCommandOptions::mounts` explicitly override inherited tables
   for that command.
3. Otherwise, when `inheritFileSystem == true` (default), select the **nearest
   configured entire mount table** (Instance → Program → Realm → Runtime).
   Mount tables are not merged. An absent file in a child provider is not
   searched in its ancestors. When root has no table, there are no preopens.
4. Inherited preopens are materialized only if root and every explicit
   descendant policy permit the service's `prestat` operation. This keeps
   default C/C++ commands with no FS authority compatible. Every actual
   request still passes service capability, call/byte quotas and descriptor
   rights. Explicit mounts retain Phase 13 setup semantics.
5. Every command creates independent virtual fd identities, offsets, flags,
   rights and reservations. Storage is shared only when the Host chooses the
   same provider or the same physical disk tree.

`Define(scope, mounts)` and `Disable(scope)` are single-assignment; duplicate
definitions are errors. `Resolve(scope)` is a Host-only configuration
snapshot returning the owner scope, mounts, disabled state and discovery
authorization (it does not grant anything). Configuring a provider does not
grant a capability. Set configurations before launching guests; already-created
sessions retain their selected mount table.

`DefineDefaultProviders(root)` installs a memory filesystem at `/` by default
when invoked: 16 MiB logical storage, 4 MiB per file, 4096 nodes.
It preserves prior Runtime filesystem definitions and explicit disables.
Use `DefaultProviderOptions::installFileSystem = false`, or install only the
filesystem default using `FileSystemService::DefineDefault(root, limits)`.
Explicit `FileSystemService::Register(root)` is idempotent for the identical
v1 contract, so legacy setup after the defaults remains valid.
No automatic disk root is exposed, and bare `Runtime::Create()` does not
implicitly install providers.

## Minimal Host configuration

Assuming existing `runtime`, `program` and compiled WASI command `module`,
with standard command providers/capabilities already configured:

```cpp
#include <nexuswasm/NativeFileSystem.hpp>

// Handle every Result in production.
auto runtimeScope = runtime.Services();
if (!runtimeScope) return runtimeScope.GetError();
auto& root = runtimeScope.Value();

// Registers the filesystem contract; preserves custom Runtime config.
auto defaults = nexus::FileSystemService::DefineDefault(root);
if (!defaults) return defaults.GetError();

auto authority = root.SetCapability(
    nexus::FileSystemService::Id(),
    nexus::Capability::Granted,
    {nexus::FileSystemService::Operations(), 2 * 1024 * 1024, 10000, 1024 * 1024});
if (!authority) return authority.GetError();

auto scope = program.Services();
if (!scope) return scope.GetError();
auto fs = nexus::NativeFileSystem::Create(
    "P:/server/resources/inventory", {64 * 1024 * 1024, 4096});
if (!fs) return fs.GetError();

const nexus::FileSystemMountRights readWrite{true, true, true, true, true, true};
auto definition = nexus::FileSystemService::Define(
    scope.Value(), {{"/", fs.Value(), readWrite}});
if (!definition) return definition.GetError();

auto limit = scope.Value().SetResourceLimit(nexus::FileSystemService::Descriptors(), 8);
if (!limit) return limit.GetError();

// No explicit command mounts: inherits Program storage.
return program.MainDomain().RunWasiCommand(module);
```

The Host supplies an existing absolute directory path. On Linux substitute
e.g. `/srv/mta/resources/inventory`. There is no ambient current working
directory mapping. With a root mount, ordinary WASI libc relative paths
such as `"settings.json"` and absolute virtual paths such as
`"/settings.json"` address the selected provider. With mount `/data`, use
`/data/settings.json`. Eight live descriptors includes the preopen; seven
additional files/directories can be open at once, subject to ancestor limits.

## Custom Resource paths and authorization (MTA-style example)

`IFileSystemProvider::RoutePath` is a virtual entry point. The Native provider
keeps it and all storage methods final, exposing two protected virtual hooks:

- `ResolvePath(request)`: select the originating provider (default), or return
  an explicitly authorized backend + its own directory handle + relative path.
- `AuthorizePath(request, route)`: inspect the caller context, operation,
  requested rights, resolved target; return an error to deny or a rights ceiling.

The request contains the mount owner scope and `RequestContext` (including
origin and root-to-origin scope identities). No guest raw pointer or native
handle is exposed. Host implementations must not retain ephemeral request
references and must synchronize shared state. The Native resolver is **one
hop**; the target's path hook is not recursively invoked. Its final storage
methods still enforce safe relative paths. A routed directory handle can
subsequently be used only with its narrowed descriptor rights. Authorization
here is at path-operation/open time; already-open descriptors are capabilities
and this is not live ACL revocation. Metadata denial requires an explicit error
from the hook; the six booleans are data/mutation/list ceilings.

```cpp
class ResourceFileSystem final : public nexus::NativeFileSystem
{
public:
    ResourceFileSystem(nexus::NativeFileSystemRoot root,
        std::shared_ptr<nexus::NativeFileSystem> accounts,
        nexus::ServiceScopeId allowedProgram)
        : NativeFileSystem(std::move(root)),
          m_accounts(std::move(accounts)), m_allowedProgram(allowedProgram) {}

protected:
    nexus::Result<nexus::FileSystemRoute> ResolvePath(
        const nexus::FileSystemPathRequest& request) override
    {
        constexpr std::string_view prefix = ":accounts/";
        if (request.path.substr(0, prefix.size()) != prefix)
            return NativeFileSystem::ResolvePath(request);

        auto root = m_accounts->Root();
        if (!root) return root.GetError();
        return nexus::FileSystemRoute{
            m_accounts, root.Value(),
            std::string(request.path.substr(prefix.size()))
        };
    }

    nexus::Result<nexus::FileSystemMountRights> AuthorizePath(
        const nexus::FileSystemPathRequest& request,
        const nexus::FileSystemRoute& route) override
    {
        if (!route.provider) return route.rights; // ordinary local path

        bool allowed = false;
        for (const auto& account : request.context.accounts)
            if (account.scope == m_allowedProgram) allowed = true;

        if (!allowed || !(request.mountScope == m_allowedProgram) ||
            (request.operation != nexus::FileSystemPathOperation::Open &&
             request.operation != nexus::FileSystemPathOperation::Stat))
            return nexus::Error{nexus::ErrorCode::ServiceCapabilityDenied,
                "Cross-resource access denied"};

        return nexus::FileSystemMountRights{}; // read/list only
    }

private:
    std::shared_ptr<nexus::NativeFileSystem> m_accounts;
    nexus::ServiceScopeId m_allowedProgram;
};
```

Construct its root token with `NativeFileSystem::OpenRoot(localHostPath)`, and
pass a separately pre-opened accounts provider and Program Services identity.
Mount the resulting shared provider using the same `FileSystemService::Define`
API. There is no hardcoded resource registry in NexusWasm: MTA or a different
Host maintains the allowed resource-to-provider mapping and chooses its own
rules. Never concatenate untrusted guest strings into a Host path.

Guest:

```cpp
std::ifstream local("settings.json");       // inventory root
std::ifstream other(":accounts/meta.xml"); // explicitly authorized accounts root
std::ofstream denied(":accounts/meta.xml"); // fails; read-only route
```

The WASI service checks original descriptor rights before routing, validates
the returned path, intersects the route ceiling with requested rights, and
rejects unauthorized writes/creation/truncation before storage. Read/write/
stat/list use the **actual target provider** pinned to the fd. Rename requires
both sides to pass path ACL and point to the same provider and mount; cross
provider/mount rename is denied. A failed operation does not fall back to a
different provider. The SDK-built guest and Host implementation in
[NativeFileSystemTests.cpp](../tests/NativeFileSystemTests.cpp) exercise this
example, including a real `std::ifstream` with the colon-prefixed path.

## Storage, security and portability

- Linux: requires kernel `openat2` support (5.6+), suitable Linux userspace
  headers, and a trusted procfs at `/proc/self/fd` for reopening pinned regular
  file identities. Uses `RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS |
  RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV`; file objects are checked before
  data access. Mutations use relative directory handles. Unsupported kernels
  fail closed when opening the root.
- Windows: targets modern Windows with the required NT relative-handle and
  POSIX disposition/rename semantics (local NTFS recommended).
  The root is opened by trusted Host path; each leaf/component is opened
  relative to a validated directory handle, with reparse checks, disk/volume
  checks and UTF-8 conversion. Alternate data streams, device/reserved names and
  ambiguous trailing-dot/space names are rejected. Unsupported volume/OS
  operations fail rather than falling back to unsafe pathname traversal.
  The Windows code uses the already loaded Windows system DLL, not a new
  third-party dependency.
- Both: single-link regular files and directories only; symlinks, junctions,
  reparse points, hard-linked files and special objects are rejected/hidden.
  No `..`, path escape, raw OS descriptor or absolute path after routing.
  Metadata includes actual type, inode, volume/device, size, links and
  read-only access/modification/change timestamps, in WASI nanoseconds.
  Directory sizes are reported as zero. Timestamp mutation is not implemented.
- Default maximum file **growth**: 256 MiB per native provider's file;
  default maximum inspected entries in a directory listing: 4096. Existing
  larger disk files may be read in bounded chunks (1 MiB per request), and
  shrinking is permitted within the configured maximum. This is **not a total
  disk quota**, total node quota, or limit on external Host writes. Configure
  filesystem/OS quotas and service budgets to limit aggregate disk use.
- I/O is synchronous. All native operations within this NexusWasm library
  serialize under a process-wide mutex (including different provider
  instances); append placement is atomic against other Nexus native operations,
  not arbitrary external writers. No custom ACL callback runs under that mutex.
  Independent command sessions are designed for the current single-guest-thread
  execution model; full M:N scheduling and asynchronous filesystem operations
  remain later work.
- Trust boundary: Host-selected roots, provider code and the Host's mount
  namespace/local filesystem administrators are trusted. Use disjoint resource
  directory trees (or consciously share storage), keep untrusted local
  processes from renaming, linking, replacing mounts or moving already-open
  directories out of their grants, and avoid writable overlapping exports
  across isolation domains. Handle-relative traversal prevents guest path
  escapes; it is not OS-process containment of an adversarial local user with
  privileges to mutate the underlying tree or procfs. Root selection itself
  must not be Guest-controlled. A native provider is not a replacement for OS
  sandboxing and disk quotas. Native Windows behavior requires testing on the
  actual filesystem/OS to be deployed.
- On other OSes, native creation returns NotSupported; portable memory and
  custom VFS providers still work.

## Acceptance

`nexuswasm.native_filesystem` tests native data/metadata, path grammar, link and
special-file blocking, descriptor independence, concurrent append, hierarchical
fallback, explicit override, disabled ancestors and alias ACLs.
`nexuswasm.native_filesystem_cpp` runs the real SDK-built C++ guest.
The two tests supplement, not replace, the 18 existing CTest cases.
Windows symlink fixture creation can require developer mode/privileges; the
test reports a skipped fixture if Windows refuses to create it. Full Windows
runtime acceptance remains a maintainer gate.
