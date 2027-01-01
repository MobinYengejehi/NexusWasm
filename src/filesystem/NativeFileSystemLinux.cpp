#if defined(__linux__)

#include "filesystem/NativeFileSystemBackend.hpp"

#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace nexus::detail
{
    namespace
    {
        Error OsError(int code = errno)
        {
            switch (code)
            {
            case ENOENT:
                return NativeFsError(ErrorCode::FileSystemNotFound);
            case EEXIST:
                return NativeFsError(ErrorCode::FileSystemAlreadyExists);
            case ENOTDIR:
                return NativeFsError(ErrorCode::FileSystemNotDirectory);
            case EISDIR:
                return NativeFsError(ErrorCode::FileSystemIsDirectory);
            case ENOTEMPTY:
                return NativeFsError(ErrorCode::FileSystemNotEmpty);
            case ENOSPC:
            case EDQUOT:
                return NativeFsError(ErrorCode::FileSystemNoSpace);
            case EFBIG:
            case EOVERFLOW:
                return NativeFsError(ErrorCode::FileSystemFileTooLarge);
            case EBADF:
                return NativeFsError(ErrorCode::FileSystemBadDescriptor);
            case ELOOP:
            case EXDEV:
            case EACCES:
            case EPERM:
            case EROFS:
            case EAGAIN:
                return NativeFsError(ErrorCode::ServiceCapabilityDenied);
            case ENOSYS:
            case EINVAL:
            case EOPNOTSUPP:
                return NativeFsError(ErrorCode::FileSystemNotSupported);
            default:
                return NativeFsError(ErrorCode::ServiceProviderFailed);
            }
        }

        class Fd final
        {
        public:
            explicit Fd(int value = -1):
                m_fd(value)
            {}

            Fd(Fd&& other) noexcept:
                m_fd(std::exchange(other.m_fd, -1))
            {}

            Fd& operator=(Fd&& other) noexcept
            {
                if (this != &other)
                {
                    if (m_fd >= 0)
                    {
                        ::close(m_fd);
                    }

                    m_fd = std::exchange(other.m_fd, -1);
                }

                return *this;
            }

            Fd(const Fd&) = delete;
            Fd& operator=(const Fd&) = delete;

            ~Fd()
            {
                if (m_fd >= 0)
                {
                    ::close(m_fd);
                }
            }

            int Get() const
            {
                return m_fd;
            }

            int Release()
            {
                return std::exchange(m_fd, -1);
            }

            explicit operator bool() const
            {
                return m_fd >= 0;
            }

        private:
            int m_fd;
        };

        // Fail closed on unsupported kernels. NO_XDEV includes bind mounts;
        // NO_SYMLINKS rejects intermediate symlinks, including magic links.
        Result<Fd> OpenRelative(int directory, const std::string& path, int flags, unsigned mode = 0)
        {
            struct open_how how{};
            how.flags = static_cast<std::uint64_t>(flags | O_CLOEXEC);
            how.mode = mode;
            how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV;

            const auto result = ::syscall(SYS_openat2, directory, path.c_str(), &how, sizeof(how));
            if (result < 0)
            {
                return OsError();
            }

            return Fd{ static_cast<int>(result) };
        }

        Result<struct stat> Info(int fd)
        {
            struct stat info{};
            if (::fstat(fd, &info) != 0)
            {
                return OsError();
            }

            if (
                (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) ||
                (S_ISREG(info.st_mode) && info.st_nlink > 1)
            )
            {
                return NativeFsError(
                    ErrorCode::ServiceCapabilityDenied,
                    "Links/special native files are not allowed."
                );
            }

            return info;
        }

        std::uint64_t TimeNs(const timespec& time)
        {
            if (time.tv_sec < 0 || time.tv_nsec < 0 || time.tv_nsec >= 1000000000L)
            {
                return 0;
            }

            const auto seconds = static_cast<std::uint64_t>(time.tv_sec);
            const auto nanos = static_cast<std::uint64_t>(time.tv_nsec);

            if (seconds > ((std::numeric_limits<std::uint64_t>::max)() - nanos) / 1000000000ull)
            {
                return 0;
            }

            return seconds * 1000000000ull + nanos;
        }

        FileSystemStat Convert(const struct stat& info)
        {
            const bool directory = S_ISDIR(info.st_mode);
            return FileSystemStat{
                directory ? FileSystemNodeKind::Directory : FileSystemNodeKind::RegularFile,
                static_cast<std::uint64_t>(info.st_ino),
                directory || info.st_size < 0 ? 0u : static_cast<std::uint64_t>(info.st_size),
                static_cast<std::uint64_t>(info.st_nlink),
                static_cast<std::uint64_t>(info.st_dev),
                TimeNs(info.st_atim),
                TimeNs(info.st_mtim),
                TimeNs(info.st_ctim)
            };
        }

        struct Owner final
        {};

        struct Node final : FileSystemNode
        {
            std::shared_ptr<Owner> owner;

            Fd handle;

            bool directory;
            bool readable;
            bool writable;

            Node(std::shared_ptr<Owner> own, Fd handle, bool dir, bool read, bool write):
                owner(std::move(own)),
                handle(std::move(handle)),
                directory(dir),
                readable(read),
                writable(write)
            {}
        };

        struct Parent final
        {
            Fd          handle;
            std::string name;
        };

        // All caller-supplied path components have already passed grammar
        // checks; parent handles are pinned before leaf mutations.
        Result<Parent> OpenParent(int directory, const std::string& normalized)
        {
            const auto slash = normalized.rfind('/');

            auto parent = OpenRelative(
                directory,
                slash == std::string::npos ? "." : normalized.substr(0, slash),
                O_PATH | O_DIRECTORY | O_NOFOLLOW
            );
            if (!parent)
            {
                return parent.GetError();
            }

            return Parent{
                std::move(parent).Value(),
                slash == std::string::npos ? normalized : normalized.substr(slash + 1)
            };
        }

        // O_PATH does not activate a device/FIFO. Only after fstat establishes
        // a single-link regular file do we reopen that EXACT pinned inode via
        // the kernel's own fd link (never a Guest-supplied procfs path).
        Result<Fd> ReopenFile(int pinned, const struct stat& expected, int flags)
        {
            const auto proc = std::string("/proc/self/fd/") + std::to_string(pinned);

            Fd fd{ ::open(proc.c_str(), flags | O_CLOEXEC | O_NONBLOCK) };
            if (!fd)
            {
                return OsError();
            }

            auto actual = Info(fd.Get());
            if (!actual)
            {
                return actual.GetError();
            }

            if (
                !S_ISREG(actual.Value().st_mode) ||
                actual.Value().st_dev != expected.st_dev ||
                actual.Value().st_ino != expected.st_ino
            )
            {
                return NativeFsError(ErrorCode::ServiceCapabilityDenied);
            }

            return fd;
        }

        class LinuxBackend final : public IFileSystemProvider
        {
        public:
            LinuxBackend(Fd root, NativeFileSystemLimits limits):
                m_owner(std::make_shared<Owner>()),
                m_root(std::make_shared<Node>(m_owner, std::move(root), true, false, false)),
                m_limits(limits)
            {}

            Result<FileSystemNodePtr> Root() override
            {
                return FileSystemNodePtr(m_root);
            }

            Result<FileSystemNodePtr> Open(
                const FileSystemNodePtr&     directory,
                std::string_view             path,
                const FileSystemOpenOptions& options
            ) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto base = Checked(directory, true);
                if (!base)
                {
                    return base.GetError();
                }

                auto normalized = NativeRelativePath(path);
                if (!normalized)
                {
                    return normalized.GetError();
                }

                const bool mustBeDirectory = options.directory || NativeDirectoryRequired(path);
                if (
                    (options.exclusive && !options.create) ||
                    (options.truncate && !options.write) ||
                    (mustBeDirectory && (options.create || options.truncate))
                )
                {
                    return NativeFsError(ErrorCode::InvalidServiceRequest);
                }

                const int access = options.write ? (options.read ? O_RDWR : O_WRONLY) : O_RDONLY;
                auto      pinned = OpenRelative(base.Value()->handle.Get(), normalized.Value(), O_PATH | O_NOFOLLOW);
                if (!pinned)
                {
                    if (!options.create || pinned.GetError().Code() != ErrorCode::FileSystemNotFound)
                    {
                        return pinned.GetError();
                    }

                    // Exclusive create is side-effect-free on an existing entry.
                    auto fresh = OpenRelative(
                        base.Value()->handle.Get(),
                        normalized.Value(),
                        access | O_CREAT | O_EXCL | O_NOFOLLOW | O_NONBLOCK,
                        0600
                    );
                    if (!fresh)
                    {
                        return fresh.GetError();
                    }

                    auto info = Info(fresh.Value().Get());
                    if (!info)
                    {
                        return info.GetError();
                    }

                    if (!S_ISREG(info.Value().st_mode))
                    {
                        return NativeFsError(ErrorCode::ServiceCapabilityDenied);
                    }

                    return FileSystemNodePtr(std::make_shared<Node>(
                        m_owner,
                        std::move(fresh).Value(),
                        false,
                        options.read,
                        options.write
                    ));
                }

                if (options.create && options.exclusive)
                {
                    return NativeFsError(ErrorCode::FileSystemAlreadyExists);
                }

                auto info = Info(pinned.Value().Get());
                if (!info)
                {
                    return info.GetError();
                }

                const bool isDirectory = S_ISDIR(info.Value().st_mode);
                if (mustBeDirectory && !isDirectory)
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }
                if (isDirectory && (options.write || options.truncate || options.create))
                {
                    return NativeFsError(ErrorCode::FileSystemIsDirectory);
                }
                if (isDirectory || (!options.read && !options.write))
                {
                    return FileSystemNodePtr(std::make_shared<Node>(
                        m_owner,
                        std::move(pinned).Value(),
                        isDirectory,
                        false,
                        false
                    ));
                }

                auto reopened = ReopenFile(pinned.Value().Get(), info.Value(), access);
                if (!reopened)
                {
                    return reopened.GetError();
                }
                if (options.truncate && ::ftruncate(reopened.Value().Get(), 0) != 0)
                {
                    return OsError();
                }

                return FileSystemNodePtr(std::make_shared<Node>(
                    m_owner,
                    std::move(reopened).Value(),
                    false,
                    options.read,
                    options.write
                ));
            }

            Result<FileSystemStat> Stat(const FileSystemNodePtr& node) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto checked = Checked(node);
                if (!checked)
                {
                    return checked.GetError();
                }

                auto info = Info(checked.Value()->handle.Get());
                if (!info)
                {
                    return info.GetError();
                }

                return Convert(info.Value());
            }

            Result<ServicePayload> Read(
                const FileSystemNodePtr& node,
                std::uint64_t            offset,
                std::uint32_t            count
            ) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto checked = DataNode(node, false);
                if (!checked)
                {
                    return checked.GetError();
                }

                if (offset > MaxOffset || count > MaxFsTransfer)
                {
                    return NativeFsError(ErrorCode::FileSystemFileTooLarge);
                }

                ServicePayload bytes(count);
                if (!count)
                {
                    return bytes;
                }

                ssize_t size;
                do
                {
                    size = ::pread(
                        checked.Value()->handle.Get(),
                        bytes.data(),
                        bytes.size(),
                        static_cast<off_t>(offset)
                    );
                } while (size < 0 && errno == EINTR);

                if (size < 0)
                {
                    return OsError();
                }

                bytes.resize(static_cast<std::size_t>(size));

                return bytes;
            }

            Result<FileSystemWriteResult> Write(
                const FileSystemNodePtr& node,
                std::uint64_t            offset,
                const ServicePayload&    bytes,
                bool                     append
            ) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto checked = DataNode(node, true);
                if (!checked)
                {
                    return checked.GetError();
                }

                const auto fd = checked.Value()->handle.Get();
                if (append)
                {
                    auto info = Info(fd);
                    if (!info)
                    {
                        return info.GetError();
                    }

                    offset = static_cast<std::uint64_t>(info.Value().st_size);
                }

                if (
                    offset > m_limits.maxFileBytes ||
                    offset > MaxOffset ||
                    bytes.size() > MaxFsTransfer ||
                    bytes.size() > m_limits.maxFileBytes - offset ||
                    bytes.size() > MaxOffset - offset
                )
                {
                    return NativeFsError(ErrorCode::FileSystemFileTooLarge);
                }

                if (bytes.empty())
                {
                    return FileSystemWriteResult{ 0, offset };
                }

                ssize_t size;
                do {
                    size = ::pwrite(fd, bytes.data(), bytes.size(), static_cast<off_t>(offset));
                } while (size < 0 && errno == EINTR);

                if (size < 0)
                {
                    return OsError();
                }

                return FileSystemWriteResult{
                    static_cast<std::uint32_t>(size),
                    offset + static_cast<std::uint64_t>(size)
                };
            }

            Result<void> Resize(const FileSystemNodePtr& node, std::uint64_t size) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto checked = DataNode(node, true);
                if (!checked)
                {
                    return checked.GetError();
                }

                if (size > m_limits.maxFileBytes || size > MaxOffset)
                {
                    return NativeFsError(ErrorCode::FileSystemFileTooLarge);
                }

                if (::ftruncate(checked.Value()->handle.Get(), static_cast<off_t>(size)) != 0)
                {
                    return OsError();
                }

                return {};
            }

            Result<void> Sync(const FileSystemNodePtr& node, bool dataOnly) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto checked = Checked(node);
                if (!checked)
                {
                    return checked.GetError();
                }

                auto fd = checked.Value()->handle.Get();
                Fd   directory;

                if (checked.Value()->directory)
                {
                    auto opened = OpenRelative(fd, ".", O_DIRECTORY | O_RDONLY);
                    if (!opened)
                    {
                        return opened.GetError();
                    }

                    directory = std::move(opened).Value();
                    fd = directory.Get();
                }

                if ((dataOnly ? ::fdatasync(fd) : ::fsync(fd)) != 0)
                {
                    return OsError();
                }

                return {};
            }

            Result<std::vector<FileSystemDirectoryEntry>> List(const FileSystemNodePtr& directory) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto base = Checked(directory, true);
                if (!base)
                {
                    return base.GetError();
                }

                auto handle = OpenRelative(base.Value()->handle.Get(), ".", O_RDONLY | O_DIRECTORY);
                if (!handle)
                {
                    return handle.GetError();
                }

                auto* stream = ::fdopendir(handle.Value().Get());
                if (!stream)
                {
                    return OsError();
                }

                (void)handle.Value().Release();

                struct Closer
                {
                    void operator()(DIR* d) const
                    {
                        ::closedir(d);
                    }
                };

                std::unique_ptr<DIR, Closer>          entries(stream);
                std::vector<FileSystemDirectoryEntry> result;

                std::uint32_t visited = 0;
                for (;;)
                {
                    errno = 0;

                    const auto* entry = ::readdir(stream);
                    if (!entry)
                    {
                        if (errno)
                        {
                            return OsError();
                        }

                        break;
                    }

                    const std::string name(entry->d_name);
                    if (name == "." || name == "..")
                    {
                        continue;
                    }

                    if (++visited > m_limits.maxDirectoryEntries)
                    {
                        return NativeFsError(ErrorCode::FileSystemNoSpace);
                    }

                    auto valid = NormalizeFileSystemPath(name);
                    if (!valid || valid.Value() != name || name.find('/') != std::string::npos)
                    {
                        continue;
                    }

                    auto opened = OpenRelative(base.Value()->handle.Get(), name, O_PATH | O_NOFOLLOW);
                    if (!opened)
                    {
                        continue; // links, foreign mount and vanished entries are hidden
                    }

                    auto info = Info(opened.Value().Get());
                    if (!info)
                    {
                        continue;
                    }

                    result.push_back({ name, Convert(info.Value()) });
                }

                std::sort(
                    result.begin(),
                    result.end(),
                    [](const auto& a, const auto& b)
                    {
                        return a.name < b.name;
                    }
                );

                return result;
            }

            Result<void> MakeDirectory(const FileSystemNodePtr& directory, std::string_view path) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto base = Checked(directory, true);
                if (!base)
                {
                    return base.GetError();
                }

                auto normalized = NativeRelativePath(path, true);
                if (!normalized)
                {
                    return normalized.GetError();
                }

                auto parent = OpenParent(base.Value()->handle.Get(), normalized.Value());
                if (!parent)
                {
                    return parent.GetError();
                }

                if (::mkdirat(parent.Value().handle.Get(), parent.Value().name.c_str(), 0700) != 0)
                {
                    return OsError();
                }

                return {};
            }

            Result<void> Remove(const FileSystemNodePtr& directory, std::string_view path, bool directoryOnly) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto base = Checked(directory, true);
                if (!base)
                {
                    return base.GetError();
                }

                auto normalized = NativeRelativePath(path, true);
                if (!normalized)
                {
                    return normalized.GetError();
                }

                auto parent = OpenParent(base.Value()->handle.Get(), normalized.Value());
                if (!parent)
                {
                    return parent.GetError();
                }

                auto& p = parent.Value();
                auto  leaf = OpenRelative(p.handle.Get(), p.name, O_PATH | O_NOFOLLOW);
                if (!leaf)
                {
                    return leaf.GetError();
                }

                auto info = Info(leaf.Value().Get());
                if (!info)
                {
                    return info.GetError();
                }

                const bool isDirectory = S_ISDIR(info.Value().st_mode);
                if ((directoryOnly || NativeDirectoryRequired(path)) && !isDirectory)
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }

                if (!directoryOnly && isDirectory)
                {
                    return NativeFsError(ErrorCode::FileSystemIsDirectory);
                }

                if (::unlinkat(p.handle.Get(), p.name.c_str(), directoryOnly ? AT_REMOVEDIR : 0) != 0)
                {
                    return OsError();
                }

                return {};
            }

            Result<void> Rename(
                const FileSystemNodePtr& sourceDirectory,
                std::string_view         source,
                const FileSystemNodePtr& targetDirectory,
                std::string_view         target
            ) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto src = Checked(sourceDirectory, true);
                if (!src)
                {
                    return src.GetError();
                }

                auto dst = Checked(targetDirectory, true);
                if (!dst)
                {
                    return dst.GetError();
                }

                auto sourcePath = NativeRelativePath(source, true);
                if (!sourcePath)
                {
                    return sourcePath.GetError();
                }

                auto targetPath = NativeRelativePath(target, true);
                if (!targetPath)
                {
                    return targetPath.GetError();
                }

                auto from = OpenParent(src.Value()->handle.Get(), sourcePath.Value());
                if (!from)
                {
                    return from.GetError();
                }

                auto to = OpenParent(dst.Value()->handle.Get(), targetPath.Value());
                if (!to)
                {
                    return to.GetError();
                }

                auto& a = from.Value();
                auto& b = to.Value();
                auto  sourceLeaf = OpenRelative(a.handle.Get(), a.name, O_PATH | O_NOFOLLOW);
                if (!sourceLeaf)
                {
                    return sourceLeaf.GetError();
                }

                auto si = Info(sourceLeaf.Value().Get());
                if (!si)
                {
                    return si.GetError();
                }

                if (
                    (NativeDirectoryRequired(source) || NativeDirectoryRequired(target)) &&
                    !S_ISDIR(si.Value().st_mode)
                )
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }

                auto targetLeaf = OpenRelative(b.handle.Get(), b.name, O_PATH | O_NOFOLLOW);
                if (targetLeaf)
                {
                    auto ti = Info(targetLeaf.Value().Get());
                    if (!ti)
                    {
                        return ti.GetError();
                    }

                    if (S_ISDIR(si.Value().st_mode) != S_ISDIR(ti.Value().st_mode))
                    {
                        return NativeFsError(
                            S_ISDIR(ti.Value().st_mode) ?
                            ErrorCode::FileSystemIsDirectory :
                            ErrorCode::FileSystemNotDirectory
                        );
                    }
                }
                else if (targetLeaf.GetError().Code() != ErrorCode::FileSystemNotFound)
                {
                    return targetLeaf.GetError();
                }

                if (::renameat(a.handle.Get(), a.name.c_str(), b.handle.Get(), b.name.c_str()) != 0)
                {
                    return OsError();
                }

                return {};
            }

        private:
            static constexpr auto MaxOffset = static_cast<std::uint64_t>((std::numeric_limits<off_t>::max)());

            std::shared_ptr<Owner> m_owner;
            std::shared_ptr<Node>  m_root;

            NativeFileSystemLimits m_limits;

            Result<std::shared_ptr<Node>> Checked(const FileSystemNodePtr& handle, bool requireDirectory = false)
            {
                auto node = std::dynamic_pointer_cast<Node>(handle);
                if (!node || node->owner != m_owner)
                {
                    return NativeFsError(ErrorCode::FileSystemBadDescriptor);
                }
                if (requireDirectory && !node->directory)
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }

                auto info = Info(node->handle.Get());
                if (!info)
                {
                    return info.GetError();
                }

                if (requireDirectory && info.Value().st_nlink == 0)
                {
                    return NativeFsError(ErrorCode::FileSystemNotFound);
                }

                return node;
            }

            Result<std::shared_ptr<Node>> DataNode(const FileSystemNodePtr& handle, bool write)
            {
                auto node = Checked(handle);
                if (!node)
                {
                    return node.GetError();
                }

                if (node.Value()->directory)
                {
                    return NativeFsError(ErrorCode::FileSystemIsDirectory);
                }

                if (write ? !node.Value()->writable : !node.Value()->readable)
                {
                    return NativeFsError(ErrorCode::ServiceCapabilityDenied);
                }

                return node;
            }
        };
    }

    Result<std::shared_ptr<IFileSystemProvider>> OpenNativeFileSystemBackend(
        const std::filesystem::path& directory,
        NativeFileSystemLimits       limits
    )
    {
        if (directory.native().find('\0') != std::string::npos)
        {
            return NativeFsError(ErrorCode::FileSystemInvalidConfiguration);
        }

        std::lock_guard lock(NativeFileSystemMutex());

        Fd root{ ::open(directory.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) };
        if (!root)
        {
            return OsError();
        }

        // Check the required kernel feature before exposing this provider.
        auto probe = OpenRelative(root.Get(), ".", O_PATH | O_DIRECTORY);
        if (!probe)
        {
            return probe.GetError();
        }

        return std::shared_ptr<IFileSystemProvider>(std::make_shared<LinuxBackend>(std::move(root), limits));
    }
}

#endif
