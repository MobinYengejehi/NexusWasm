#include "filesystem/FileSystemPath.hpp"

#include <algorithm>
#include <atomic>
#include <limits>
#include <map>
#include <mutex>

namespace nexus
{
    namespace
    {
        Error FsError(ErrorCode code)
        {
            return Error{
                code,
                "Memory filesystem operation failed."
            };
        }

        struct Storage
        {
            const MemoryFileSystemLimits limits;

            std::mutex mutex;

            std::atomic<std::uint64_t> bytes{ 0 };
            std::atomic<std::uint32_t> nodes{ 0 };

            std::uint64_t nextInode = 1;

            explicit Storage(MemoryFileSystemLimits value):
                limits(value)
            {}
        };

        struct Node final : FileSystemNode
        {
            std::shared_ptr<Storage> storage;

            const FileSystemNodeKind kind;
            const std::uint64_t      inode;

            bool linked = true;

            std::weak_ptr<Node> parent;

            std::map<std::string, std::shared_ptr<Node>, std::less<>> children;

            ServicePayload data;

            Node(std::shared_ptr<Storage> owner, FileSystemNodeKind type):
                storage(std::move(owner)),
                kind(type),
                inode(storage->nextInode++)
            {
                ++storage->nodes;
            }

            ~Node() override
            {
                storage->bytes -= data.size();
                --storage->nodes;
            }
        };

        using NodePtr = std::shared_ptr<Node>;

        constexpr auto Dir = FileSystemNodeKind::Directory;
        constexpr auto File = FileSystemNodeKind::RegularFile;

        class MemoryFileSystem final : public IFileSystemProvider
        {
        public:
            explicit MemoryFileSystem(MemoryFileSystemLimits limits):
                m_storage(std::make_shared<Storage>(limits)),
                m_root(std::make_shared<Node>(m_storage, Dir))
            {}

            Result<FileSystemNodePtr> Root() override
            {
                return FileSystemNodePtr{ m_root };
            }

            Result<FileSystemNodePtr> Open(
                const FileSystemNodePtr&     directory,
                std::string_view             path,
                const FileSystemOpenOptions& options
            ) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto normalized = detail::NormalizeFileSystemPath(path);
                if (!normalized)
                {
                    return normalized.GetError();
                }

                const bool mustBeDirectory = options.directory || path.back() == '/' || detail::HasFinalDot(path);

                auto base = CheckedDirectory(directory);
                if (!base)
                {
                    return base.GetError();
                }

                if (options.exclusive && !options.create)
                {
                    return FsError(ErrorCode::FileSystemInvalidPath);
                }
                if (options.truncate && !options.write)
                {
                    return FsError(ErrorCode::ServiceCapabilityDenied);
                }

                NodePtr node;
                if (normalized.Value() == ".")
                {
                    node = base.Value();
                    if (options.create && options.exclusive)
                    {
                        return FsError(ErrorCode::FileSystemAlreadyExists);
                    }
                }
                else
                {
                    auto location = Parent(base.Value(), normalized.Value());
                    if (!location)
                    {
                        return location.GetError();
                    }

                    auto& [parent, name] = location.Value();
                    auto  found = parent->children.find(name);
                    if (found == parent->children.end())
                    {
                        if (!options.create || mustBeDirectory)
                        {
                            return FsError(ErrorCode::FileSystemNotFound);
                        }
                        if (Depth(parent) >= detail::MaxFsComponents)
                        {
                            return FsError(ErrorCode::FileSystemNoSpace);
                        }

                        auto created = NewNode(File);
                        if (!created)
                        {
                            return created.GetError();
                        }

                        node = std::move(created).Value();

                        parent->children.emplace(name, node);

                        node->parent = parent;
                    }
                    else
                    {
                        if (options.create && options.exclusive)
                        {
                            return FsError(ErrorCode::FileSystemAlreadyExists);
                        }

                        node = found->second;
                    }
                }

                if (mustBeDirectory && node->kind != Dir)
                {
                    return FsError(ErrorCode::FileSystemNotDirectory);
                }
                if (node->kind == Dir && (options.truncate || options.write))
                {
                    return FsError(ErrorCode::FileSystemIsDirectory);
                }

                if (options.truncate)
                {
                    auto resized = ResizeLocked(node, 0);
                    if (!resized)
                    {
                        return resized.GetError();
                    }
                }

                return FileSystemNodePtr{ node };
            }

            Result<FileSystemStat> Stat(const FileSystemNodePtr& handle) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto node = Checked(handle);
                if (!node)
                {
                    return node.GetError();
                }

                return Info(node.Value());
            }

            Result<ServicePayload> Read(
                const FileSystemNodePtr& handle,
                std::uint64_t            offset,
                std::uint32_t            count
            ) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto node = CheckedFile(handle);
                if (!node)
                {
                    return node.GetError();
                }

                if (count > detail::MaxFsTransfer)
                {
                    return FsError(ErrorCode::FileSystemFileTooLarge);
                }

                const auto& data = node.Value()->data;
                if (offset >= data.size())
                {
                    return ServicePayload{};
                }

                const auto start = static_cast<std::size_t>(offset);
                const auto size = (std::min)(static_cast<std::size_t>(count), data.size() - start);

                return ServicePayload(data.data() + start, data.data() + start + size);
            }

            Result<FileSystemWriteResult> Write(
                const FileSystemNodePtr& handle,
                std::uint64_t            offset,
                const ServicePayload&    bytes,
                bool                     append
            ) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto checked = CheckedFile(handle);
                if (!checked)
                {
                    return checked.GetError();
                }

                auto& node = checked.Value();

                if (append)
                {
                    offset = node->data.size();
                }

                if (
                    bytes.size() > detail::MaxFsTransfer ||
                    bytes.size() > (std::numeric_limits<std::uint64_t>::max)() - offset
                )
                {
                    return FsError(ErrorCode::FileSystemFileTooLarge);
                }

                if (bytes.empty())
                {
                    return FileSystemWriteResult{ 0, offset };
                }

                const auto end = offset + bytes.size();
                if (end > node->data.size())
                {
                    auto resized = ResizeLocked(node, end);
                    if (!resized)
                    {
                        return resized.GetError();
                    }
                }

                std::copy(bytes.begin(), bytes.end(), node->data.data() + static_cast<std::size_t>(offset));

                return FileSystemWriteResult{ static_cast<std::uint32_t>(bytes.size()), end };
            }

            Result<void> Resize(const FileSystemNodePtr& handle, std::uint64_t size) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto checked = CheckedFile(handle);
                if (!checked)
                {
                    return checked.GetError();
                }

                return ResizeLocked(checked.Value(), size);
            }

            Result<void> Sync(const FileSystemNodePtr& handle, bool) override
            {
                auto checked = Checked(handle);
                if (!checked)
                {
                    return checked.GetError();
                }

                return {};
            }

            Result<std::vector<FileSystemDirectoryEntry>> List(const FileSystemNodePtr& handle) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto directory = CheckedDirectory(handle);
                if (!directory)
                {
                    return directory.GetError();
                }

                std::vector<FileSystemDirectoryEntry> entries;
                entries.reserve(directory.Value()->children.size());

                for (const auto& [name, node] : directory.Value()->children)
                {
                    entries.push_back({ name, Info(node) });
                }

                return entries;
            }

            Result<void> MakeDirectory(const FileSystemNodePtr& handle, std::string_view path) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto location = Location(handle, path);
                if (!location)
                {
                    return location.GetError();
                }

                auto& [parent, name] = location.Value();
                if (parent->children.find(name) != parent->children.end())
                {
                    return FsError(ErrorCode::FileSystemAlreadyExists);
                }

                if (Depth(parent) >= detail::MaxFsComponents)
                {
                    return FsError(ErrorCode::FileSystemNoSpace);
                }

                auto created = NewNode(Dir);
                if (!created)
                {
                    return created.GetError();
                }

                created.Value()->parent = parent;

                parent->children.emplace(name, std::move(created).Value());

                return {};
            }

            Result<void> Remove(const FileSystemNodePtr& handle, std::string_view path, bool directoryOnly) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto location = Location(handle, path);
                if (!location)
                {
                    return location.GetError();
                }

                auto& [parent, name] = location.Value();
                auto  found = parent->children.find(name);
                if (found == parent->children.end())
                {
                    return FsError(ErrorCode::FileSystemNotFound);
                }

                auto node = found->second;
                if ((directoryOnly || path.back() == '/') && node->kind != Dir)
                {
                    return FsError(ErrorCode::FileSystemNotDirectory);
                }
                if (!directoryOnly && node->kind == Dir)
                {
                    return FsError(ErrorCode::FileSystemIsDirectory);
                }
                if (!node->children.empty())
                {
                    return FsError(ErrorCode::FileSystemNotEmpty);
                }

                node->linked = false;
                node->parent.reset();

                parent->children.erase(found);

                return {};
            }

            Result<void> Rename(
                const FileSystemNodePtr& sourceDirectory,
                std::string_view         source,
                const FileSystemNodePtr& targetDirectory,
                std::string_view         target
            ) override
            {
                std::lock_guard lock(m_storage->mutex);

                auto from = Location(sourceDirectory, source);
                if (!from)
                {
                    return from.GetError();
                }

                auto to = Location(targetDirectory, target);
                if (!to)
                {
                    return to.GetError();
                }

                auto& [sourceParent, sourceName] = from.Value();
                auto& [targetParent, targetName] = to.Value();
                auto  found = sourceParent->children.find(sourceName);
                if (found == sourceParent->children.end())
                {
                    return FsError(ErrorCode::FileSystemNotFound);
                }

                auto node = found->second;

                if ((source.back() == '/' || target.back() == '/') && node->kind != Dir)
                {
                    return FsError(ErrorCode::FileSystemNotDirectory);
                }

                if (sourceParent == targetParent && sourceName == targetName)
                {
                    return {};
                }

                // Never attach a directory to itself or any of its descendants.
                for (auto current = targetParent; current; current = current->parent.lock())
                {
                    if (current == node)
                    {
                        return FsError(ErrorCode::FileSystemInvalidPath);
                    }
                }

                // Bound absolute tree depth as well as each relative path.
                // Otherwise repeated mkdir/open or rename through directory
                // handles could construct a destructor-recursion DoS.
                if (Depth(targetParent) + 1 + Height(node) > detail::MaxFsComponents)
                {
                    return FsError(ErrorCode::FileSystemNoSpace);
                }

                auto existing = targetParent->children.find(targetName);
                if (existing != targetParent->children.end())
                {
                    auto previous = existing->second;
                    if (previous->kind != node->kind)
                    {
                        return FsError(
                            previous->kind == Dir ?
                            ErrorCode::FileSystemIsDirectory :
                            ErrorCode::FileSystemNotDirectory
                        );
                    }

                    if (!previous->children.empty())
                    {
                        return FsError(ErrorCode::FileSystemNotEmpty);
                    }

                    previous->linked = false;
                    previous->parent.reset();

                    existing->second = node;
                }
                else
                {
                    targetParent->children.emplace(targetName, node);
                }

                node->parent = targetParent;

                sourceParent->children.erase(found);

                return {};
            }

        private:
            using ParentAndName = std::pair<NodePtr, std::string>;

            std::shared_ptr<Storage> m_storage;
            NodePtr                  m_root;

            Result<NodePtr> Checked(const FileSystemNodePtr& handle) const
            {
                auto node = std::dynamic_pointer_cast<Node>(handle);
                if (!node || node->storage != m_storage)
                {
                    return FsError(ErrorCode::FileSystemBadDescriptor);
                }

                return node;
            }

            Result<NodePtr> CheckedDirectory(const FileSystemNodePtr& handle) const
            {
                auto checked = Checked(handle);
                if (!checked)
                {
                    return checked.GetError();
                }

                if (checked.Value()->kind != Dir)
                {
                    return FsError(ErrorCode::FileSystemNotDirectory);
                }
                if (!checked.Value()->linked)
                {
                    return FsError(ErrorCode::FileSystemNotFound);
                }

                return checked.Value();
            }

            Result<NodePtr> CheckedFile(const FileSystemNodePtr& handle) const
            {
                auto checked = Checked(handle);
                if (!checked)
                {
                    return checked.GetError();
                }

                if (checked.Value()->kind != File)
                {
                    return FsError(ErrorCode::FileSystemIsDirectory);
                }

                return checked.Value();
            }

            Result<NodePtr> NewNode(FileSystemNodeKind kind)
            {
                if (m_storage->nodes >= m_storage->limits.maxNodes || m_storage->nextInode == 0)
                {
                    return FsError(ErrorCode::FileSystemNoSpace);
                }

                return std::make_shared<Node>(m_storage, kind);
            }

            static std::size_t Depth(NodePtr node)
            {
                std::size_t depth = 0;
                for (auto parent = node->parent.lock(); parent; parent = parent->parent.lock())
                {
                    ++depth;
                }

                return depth;
            }

            // Recursion is bounded by the same invariant on the existing tree.
            static std::size_t Height(const NodePtr& node)
            {
                std::size_t result = 0;
                for (const auto& entry : node->children)
                {
                    result = (std::max)(result, std::size_t{ 1 } + Height(entry.second));
                }

                return result;
            }

            static FileSystemStat Info(const NodePtr& node)
            {
                return FileSystemStat{
                    node->kind,
                    node->inode,
                    node->data.size(),
                    node->linked ? 1u : 0u
                };
            }

            Result<void> ResizeLocked(const NodePtr& node, std::uint64_t size)
            {
                const auto old = node->data.size();

                if (size > m_storage->limits.maxFileBytes)
                {
                    return FsError(ErrorCode::FileSystemFileTooLarge);
                }
                if (size > old && size - old > m_storage->limits.maxStorageBytes - m_storage->bytes.load())
                {
                    return FsError(ErrorCode::FileSystemNoSpace);
                }

                // Release retained capacity on shrink so repeated grow/shrink
                // cycles across files cannot evade the logical storage bound.
                if (size < old)
                {
                    ServicePayload smaller(
                        node->data.data(),
                        node->data.data() + static_cast<std::size_t>(size)
                    );

                    node->data.swap(smaller);
                }
                else
                {
                    node->data.resize(static_cast<std::size_t>(size), 0);
                }

                if (size > old)
                {
                    m_storage->bytes += size - old;
                }
                else
                {
                    m_storage->bytes -= old - size;
                }

                return {};
            }

            static Result<ParentAndName> Parent(NodePtr base, std::string_view path)
            {
                if (path == ".")
                {
                    return FsError(ErrorCode::FileSystemInvalidPath);
                }

                for (;;)
                {
                    const auto slash = path.find('/');
                    if (slash == std::string_view::npos)
                    {
                        return ParentAndName{ std::move(base), std::string(path) };
                    }

                    auto found = base->children.find(path.substr(0, slash));
                    if (found == base->children.end())
                    {
                        return FsError(ErrorCode::FileSystemNotFound);
                    }
                    if (found->second->kind != Dir)
                    {
                        return FsError(ErrorCode::FileSystemNotDirectory);
                    }

                    base = found->second;

                    path.remove_prefix(slash + 1);
                }
            }

            Result<ParentAndName> Location(const FileSystemNodePtr& handle, std::string_view path) const
            {
                auto normalized = detail::NormalizeFileSystemPath(path);
                if (!normalized)
                {
                    return normalized.GetError();
                }

                // Do not turn a trailing "/." into a directory deletion or
                // rename of the preceding component.
                if (detail::HasFinalDot(path))
                {
                    return FsError(ErrorCode::FileSystemInvalidPath);
                }

                auto base = CheckedDirectory(handle);
                if (!base)
                {
                    return base.GetError();
                }

                return Parent(base.Value(), normalized.Value());
            }
        };
    }

    Result<std::shared_ptr<IFileSystemProvider>> CreateMemoryFileSystem(MemoryFileSystemLimits limits)
    {
        if (
            limits.maxNodes == 0 || limits.maxNodes > 65536 ||
            limits.maxStorageBytes > 1024ull * 1024 * 1024 ||
            limits.maxFileBytes > limits.maxStorageBytes
        )
        {
            return Error{
                ErrorCode::FileSystemInvalidConfiguration,
                "Invalid memory filesystem limits."
            };
        }

        try
        {
            return std::shared_ptr<IFileSystemProvider>{ std::make_shared<MemoryFileSystem>(limits) };
        }
        catch (...)
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Could not create memory filesystem."
            };
        }
    }
}
