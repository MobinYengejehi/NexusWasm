#pragma once

#ifndef NEXUSWASM_FILESYSTEM_SERVICE_HEADER
#define NEXUSWASM_FILESYSTEM_SERVICE_HEADER

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nexuswasm/Service.hpp>

namespace nexus
{
    enum class FileSystemNodeKind : std::uint8_t
    {
        Directory,
        RegularFile
    };

    struct FileSystemStat final
    {
        FileSystemNodeKind kind = FileSystemNodeKind::RegularFile;
        std::uint64_t      inode = 0;
        std::uint64_t      size = 0;
        std::uint64_t      links = 1;
        std::uint64_t      device = 0;
        std::uint64_t      accessTimeNs = 0;
        std::uint64_t      modificationTimeNs = 0;
        std::uint64_t      changeTimeNs = 0;
    };

    struct FileSystemDirectoryEntry final
    {
        std::string    name;
        FileSystemStat stat;
    };

    struct FileSystemOpenOptions final
    {
        bool create = false;
        bool exclusive = false;
        bool truncate = false;
        bool directory = false;
        bool read = false;
        bool write = false;
    };

    struct FileSystemWriteResult final
    {
        std::uint32_t count = 0;

        // Actual end offset, including atomic append placement.
        std::uint64_t endOffset = 0;
    };

    // Host-only, provider-owned identity. Retaining a handle keeps the opened
    // object alive; rename/unlink must not retarget an existing handle.
    class NEXUSWASM_API FileSystemNode
    {
    public:
        virtual ~FileSystemNode() = default;
    };

    using FileSystemNodePtr = std::shared_ptr<FileSystemNode>;

    // Coarse mount authority, further restricted by per-descriptor rights
    // and inherited ServiceScope policy. Defaults to read-only.
    struct FileSystemMountRights final
    {
        bool read = true;
        bool write = false;
        bool create = false;
        bool remove = false;
        bool rename = false;
        bool list = true;
    };

    enum class FileSystemPathOperation : std::uint8_t
    {
        Open,
        Stat,
        MakeDirectory,
        Unlink,
        RemoveDir,
        RenameSource,
        RenameTarget
    };

    class IFileSystemProvider;

    // Host-only context. The Service context exposes the caller's scope and
    // ancestor identities, and is valid only for the duration of this call.
    struct FileSystemPathRequest final
    {
        const RequestContext&    context;
        ServiceScopeId           mountScope;
        FileSystemPathOperation  operation;
        const FileSystemNodePtr& directory;
        std::string_view         path;
        FileSystemOpenOptions    openOptions{};
        std::uint64_t            requestedRights = 0;
        std::uint64_t            requestedInheritingRights = 0;
    };

    // Null provider means the originating provider. A non-null provider is
    // explicit Host authority to route to that backend's directory handle.
    // These rights are a ceiling, never a way to increase Guest rights.
    struct FileSystemRoute final
    {
        std::shared_ptr<IFileSystemProvider> provider;
        FileSystemNodePtr                    directory;
        std::string                          path;
        FileSystemMountRights                rights{ true, true, true, true, true, true };
    };

    // A trusted backend. Path arguments are normalized relative to the given
    // directory handle; providers MUST enforce containment and reject links
    // escaping that handle. No OS descriptor is exposed to the Guest.
    class NEXUSWASM_API IFileSystemProvider
    {
    public:
        virtual ~IFileSystemProvider() = default;

        // Invoked after service and descriptor checks but before strict path
        // validation. Only the returned relative path reaches storage. A
        // custom provider may interpret aliases and restrict routed rights.
        virtual Result<FileSystemRoute> RoutePath(const FileSystemPathRequest& request)
        {
            return FileSystemRoute{ {}, request.directory, std::string(request.path) };
        }

        virtual Result<FileSystemNodePtr> Root() = 0;

        virtual Result<FileSystemNodePtr> Open(
            const FileSystemNodePtr&     directory,
            std::string_view             path,
            const FileSystemOpenOptions& options
        ) = 0;

        virtual Result<FileSystemStat> Stat(const FileSystemNodePtr& node) = 0;
        virtual Result<ServicePayload> Read(
            const FileSystemNodePtr& node,
            std::uint64_t            offset,
            std::uint32_t            count
        ) = 0;
        virtual Result<FileSystemWriteResult> Write(
            const FileSystemNodePtr& node,
            std::uint64_t            offset,
            const ServicePayload&    bytes,
            bool                     append
        ) = 0;

        virtual Result<void> Resize(const FileSystemNodePtr& node, std::uint64_t size) = 0;
        virtual Result<void> Sync(const FileSystemNodePtr& node, bool dataOnly) = 0;

        virtual Result<std::vector<FileSystemDirectoryEntry>> List(const FileSystemNodePtr& directory) = 0;

        virtual Result<void> MakeDirectory(const FileSystemNodePtr& directory, std::string_view path) = 0;

        virtual Result<void> Remove(const FileSystemNodePtr& directory, std::string_view path, bool directoryOnly) = 0;
        virtual Result<void> Rename(
            const FileSystemNodePtr& sourceDirectory,
            std::string_view         source,
            const FileSystemNodePtr& targetDirectory,
            std::string_view         target
        ) = 0;
    };

    struct FileSystemMount final
    {
        std::string                          guestPath;
        std::shared_ptr<IFileSystemProvider> provider;
        FileSystemMountRights                rights;
    };

    struct WasiCommandOptions final
    {
        std::vector<FileSystemMount> mounts;
        std::uint32_t                maxFileDescriptors = 128; // includes preopens, excludes stdio
        bool                         inheritFileSystem = true; // empty mounts inherit unless false
    };

    struct FileSystemScopeBinding final
    {
        std::vector<FileSystemMount>  mounts;
        std::optional<ServiceScopeId> owner;

        bool disabled = false;
        bool discoveryAllowed = false; // capability permits inherited preopen discovery
    };

    struct MemoryFileSystemLimits final
    {
        std::uint64_t maxStorageBytes = 16 * 1024 * 1024;
        std::uint64_t maxFileBytes = 4 * 1024 * 1024;
        std::uint32_t maxNodes = 4096; // includes root and unlinked live nodes
    };

    // Explicit, portable memory provider. No ambient host filesystem access.
    [[nodiscard]]
    NEXUSWASM_API Result<std::shared_ptr<IFileSystemProvider>> CreateMemoryFileSystem(
        MemoryFileSystemLimits limits = {}
    );

    class NEXUSWASM_API FileSystemService final
    {
    public:
        static ServiceId Id();

        static constexpr std::uint32_t Version() noexcept
        {
            return 1;
        }

        static FrontendId WasiPreview1Frontend();

        // Returns the complete v1 allowlist for explicit Host policy setup.
        static std::vector<std::string> Operations();

        // Idempotent for the identical v1 contract; incompatible registrations fail.
        static Result<void>             Register(const ServiceScope& runtime);
        static ResourceId               Descriptors();

        // Immutable configuration at a scope; absent means inherit. A
        // disabled ancestor is a barrier, including explicit command mounts.
        static Result<void> Define(const ServiceScope& scope, std::vector<FileSystemMount> mounts);
        static Result<void> Disable(const ServiceScope& scope);

        static Result<FileSystemScopeBinding> Resolve(const ServiceScope& scope);

        // Runtime-only, preserves existing definition or disabled state.
        // Registers the v1 service if necessary, never grants capability.
        static Result<ProviderInstallStatus> DefineDefault(
            const ServiceScope&    runtime,
            MemoryFileSystemLimits limits = {}
        );
    };
}

#endif
