#include "filesystem/NativeFileSystemBackend.hpp"

#include <stdexcept>

namespace nexus::detail
{
    std::mutex& NativeFileSystemMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

#if !defined(__linux__) && !defined(_WIN32)
    Result<std::shared_ptr<IFileSystemProvider>> OpenNativeFileSystemBackend(
        const std::filesystem::path&,
        NativeFileSystemLimits
    )
    {
        return NativeFsError(
            ErrorCode::FileSystemNotSupported,
            "Native VFS is not available on this platform."
        );
    }
#endif
}

namespace nexus
{
    NativeFileSystem::NativeFileSystem(NativeFileSystemRoot root):
        m_backend(std::move(root.m_backend))
    {
        if (!m_backend)
        {
            throw std::invalid_argument("NativeFileSystem requires an opened root.");
        }
    }

    NativeFileSystem::~NativeFileSystem() = default;

    Result<NativeFileSystemRoot> NativeFileSystem::OpenRoot(
        const std::filesystem::path& directory,
        NativeFileSystemLimits       limits
    )
    {
        if (
            !directory.is_absolute() ||
            limits.maxFileBytes == 0 ||
            limits.maxFileBytes > 0x7fffffffffffffffull ||
            limits.maxDirectoryEntries == 0 ||
            limits.maxDirectoryEntries > 65536
        )
        {
            return detail::NativeFsError(
                ErrorCode::FileSystemInvalidConfiguration,
                "Native VFS requires an absolute existing directory and valid bounds."
            );
        }

        auto backend = detail::OpenNativeFileSystemBackend(directory, limits);
        if (!backend)
        {
            return backend.GetError();
        }

        return NativeFileSystemRoot(std::move(backend).Value());
    }

    Result<std::shared_ptr<NativeFileSystem>> NativeFileSystem::Create(
        const std::filesystem::path& directory,
        NativeFileSystemLimits       limits
    )
    {
        auto root = OpenRoot(directory, limits);
        if (!root)
        {
            return root.GetError();
        }

        return std::make_shared<NativeFileSystem>(std::move(root).Value());
    }

    Result<FileSystemRoute> NativeFileSystem::ResolvePath(const FileSystemPathRequest& request)
    {
        return IFileSystemProvider::RoutePath(request);
    }

    Result<FileSystemMountRights> NativeFileSystem::AuthorizePath(
        const FileSystemPathRequest&,
        const FileSystemRoute& route
    )
    {
        return route.rights;
    }

    Result<FileSystemRoute> NativeFileSystem::RoutePath(const FileSystemPathRequest& request)
    {
        auto route = ResolvePath(request);
        if (!route)
        {
            return route.GetError();
        }

        auto authorized = AuthorizePath(request, route.Value());
        if (!authorized)
        {
            return authorized.GetError();
        }

        auto&       rights = route.Value().rights;
        const auto& ceiling = authorized.Value();

        rights = {
            rights.read && ceiling.read,
            rights.write && ceiling.write,
            rights.create && ceiling.create,
            rights.remove && ceiling.remove,
            rights.rename && ceiling.rename,
            rights.list && ceiling.list
        };

        return route;
    }

    Result<FileSystemNodePtr> NativeFileSystem::Root()
    {
        return m_backend->Root();
    }

    Result<FileSystemNodePtr> NativeFileSystem::Open(
        const FileSystemNodePtr&     directory,
        std::string_view             path,
        const FileSystemOpenOptions& options
    )
    {
        return m_backend->Open(directory, path, options);
    }

    Result<FileSystemStat> NativeFileSystem::Stat(const FileSystemNodePtr& node)
    {
        return m_backend->Stat(node);
    }

    Result<ServicePayload> NativeFileSystem::Read(
        const FileSystemNodePtr& node,
        std::uint64_t            offset,
        std::uint32_t            count
    )
    {
        return m_backend->Read(node, offset, count);
    }

    Result<FileSystemWriteResult> NativeFileSystem::Write(
        const FileSystemNodePtr& node,
        std::uint64_t            offset,
        const ServicePayload&    bytes,
        bool                     append
    )
    {
        return m_backend->Write(node, offset, bytes, append);
    }

    Result<void> NativeFileSystem::Resize(const FileSystemNodePtr& node, std::uint64_t size)
    {
        return m_backend->Resize(node, size);
    }

    Result<void> NativeFileSystem::Sync(const FileSystemNodePtr& node, bool dataOnly)
    {
        return m_backend->Sync(node, dataOnly);
    }

    Result<std::vector<FileSystemDirectoryEntry>> NativeFileSystem::List(const FileSystemNodePtr& directory)
    {
        return m_backend->List(directory);
    }

    Result<void> NativeFileSystem::MakeDirectory(const FileSystemNodePtr& directory, std::string_view path)
    {
        return m_backend->MakeDirectory(directory, path);
    }

    Result<void> NativeFileSystem::Remove(
        const FileSystemNodePtr& directory,
        std::string_view         path,
        bool                     directoryOnly
    )
    {
        return m_backend->Remove(directory, path, directoryOnly);
    }

    Result<void> NativeFileSystem::Rename(
        const FileSystemNodePtr& sourceDirectory,
        std::string_view         source,
        const FileSystemNodePtr& targetDirectory,
        std::string_view         target
    )
    {
        return m_backend->Rename(sourceDirectory, source, targetDirectory, target);
    }
}
