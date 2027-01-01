#pragma once

#ifndef NEXUSWASM_NATIVE_FILESYSTEM_HEADER
#define NEXUSWASM_NATIVE_FILESYSTEM_HEADER

#include <filesystem>
#include <nexuswasm/FileSystemService.hpp>

namespace nexus
{
    struct NativeFileSystemLimits final
    {
        std::uint64_t maxFileBytes = 256ull * 1024 * 1024;
        std::uint32_t maxDirectoryEntries = 4096;
    };

    // Opaque, Host-opened root. No guest-controlled OS path or raw handle
    // can be substituted for this capability. Copies share the opened root.
    class NEXUSWASM_API NativeFileSystemRoot final
    {
    public:
        NativeFileSystemRoot(const NativeFileSystemRoot&) = default;
        NativeFileSystemRoot(NativeFileSystemRoot&&) noexcept = default;
        NativeFileSystemRoot& operator=(const NativeFileSystemRoot&) = default;
        NativeFileSystemRoot& operator=(NativeFileSystemRoot&&) noexcept = default;

        ~NativeFileSystemRoot() = default;

    private:
        std::shared_ptr<IFileSystemProvider> m_backend;

        explicit NativeFileSystemRoot(std::shared_ptr<IFileSystemProvider> backend):
            m_backend(std::move(backend))
        {}

        friend class NativeFileSystem;
    };

    // Extensible routing/ACL layer over the non-overridable native storage
    // core. Subclasses can grant explicit aliases to other pre-opened roots.
    // They never need to rewrite the platform-specific handle traversal.
    class NEXUSWASM_API NativeFileSystem : public IFileSystemProvider
    {
    public:
        explicit NativeFileSystem(NativeFileSystemRoot root);
        ~NativeFileSystem() override;

        NativeFileSystem(const NativeFileSystem&) = delete;
        NativeFileSystem& operator=(const NativeFileSystem&) = delete;

        [[nodiscard]]
        static Result<NativeFileSystemRoot> OpenRoot(
            const std::filesystem::path& directory,
            NativeFileSystemLimits       limits = {}
        );

        [[nodiscard]]
        static Result<std::shared_ptr<NativeFileSystem>> Create(
            const std::filesystem::path& directory,
            NativeFileSystemLimits       limits = {}
        );

        Result<FileSystemRoute>   RoutePath(const FileSystemPathRequest& request) final;
        Result<FileSystemNodePtr> Root() final;
        Result<FileSystemNodePtr> Open(
            const FileSystemNodePtr&     directory,
            std::string_view             path,
            const FileSystemOpenOptions& options
        ) final;

        Result<FileSystemStat>        Stat(const FileSystemNodePtr& node) final;
        Result<ServicePayload>        Read(
            const FileSystemNodePtr& node,
            std::uint64_t            offset,
            std::uint32_t            count
        ) final;
        Result<FileSystemWriteResult> Write(
            const FileSystemNodePtr& node,
            std::uint64_t            offset,
            const ServicePayload&    bytes,
            bool                     append
        ) final;

        Result<void> Resize(const FileSystemNodePtr& node, std::uint64_t size) final;
        Result<void> Sync(const FileSystemNodePtr& node, bool dataOnly) final;

        Result<std::vector<FileSystemDirectoryEntry>> List(const FileSystemNodePtr& directory) final;

        Result<void> MakeDirectory(const FileSystemNodePtr& directory, std::string_view path) final;
        Result<void> Remove(const FileSystemNodePtr& directory, std::string_view path, bool directoryOnly) final;
        Result<void> Rename(
            const FileSystemNodePtr& sourceDirectory,
            std::string_view         source,
            const FileSystemNodePtr& targetDirectory,
            std::string_view         target
        ) final;

    protected:
        // Default resolver is identity; final route validation rejects unsafe
        // paths. Override to implement Host-specific aliases, not OS paths.
        virtual Result<FileSystemRoute> ResolvePath(const FileSystemPathRequest& request);

        // Inspect caller scopes, requested operation and resolved route. A
        // failure denies the operation; returned rights further narrow it.
        virtual Result<FileSystemMountRights> AuthorizePath(
            const FileSystemPathRequest& request,
            const FileSystemRoute&       route
        );

    private:
        std::shared_ptr<IFileSystemProvider> m_backend;
    };
}

#endif
