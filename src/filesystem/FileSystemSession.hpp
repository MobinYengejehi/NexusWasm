#pragma once

#include <map>
#include <nexuswasm/FileSystemService.hpp>

namespace nexus::detail
{
    // Private v1 service wire format: fixed little-endian fields followed by
    // length-prefixed paths and bytes. Never serialize host pointers.
    enum class FsOp
    {
        Prestat, Open, Close, Fdstat, SetRights, SetFlags, Read, Write,
        Pread, Pwrite, Seek, Tell, Stat, PathStat, Resize, Sync, Datasync,
        Readdir, Mkdir, Unlink, Rmdir, Rename, Count
    };

    inline constexpr const char* FsOperationNames[] = {
        "prestat", "open", "close", "fdstat", "set_rights", "set_flags", "read", "write",
        "pread", "pwrite", "seek", "tell", "stat", "path_stat", "resize", "sync", "datasync",
        "readdir", "mkdir", "unlink", "rmdir", "rename"
    };

    static_assert(sizeof(FsOperationNames) / sizeof(FsOperationNames[0]) == static_cast<std::size_t>(FsOp::Count));

    struct FsRequest
    {
        std::uint32_t  fd = 0;
        std::uint32_t  other = 0;
        std::uint64_t  a = 0;
        std::uint64_t  b = 0;
        std::uint64_t  c = 0;
        std::uint32_t  flags = 0;
        std::string    path;
        std::string    target;
        ServicePayload bytes;
    };

    class FileSystemSession final
    {
    public:
        static Result<std::shared_ptr<FileSystemSession>> Create(
            const ServiceScope&       scope,
            const WasiCommandOptions& options
        );

        Result<ServicePayload> Dispatch(FsOp operation, const FsRequest& request);

    private:
        struct Descriptor
        {
            std::size_t mount = 0;

            std::shared_ptr<IFileSystemProvider> provider;

            FileSystemNodePtr  node;
            FileSystemNodeKind kind = FileSystemNodeKind::RegularFile;

            std::uint64_t offset = 0;
            std::uint64_t rights = 0;
            std::uint64_t inheriting = 0;
            std::uint32_t flags = 0;

            bool preopen = false;

            ResourceReservation lease;
        };

        explicit FileSystemSession(ServiceScope scope, const WasiCommandOptions& options, ServiceScopeId mountScope):
            m_scope(std::move(scope)),
            m_mountScope(mountScope),
            m_mounts(options.mounts),
            m_limit(options.maxFileDescriptors)
        {}

        Result<ServicePayload> Process(const RequestContext& context, const ServicePayload& payload);
        Result<std::uint32_t>  AddDescriptor(Descriptor descriptor);

        ServiceScope   m_scope;
        ServiceScopeId m_mountScope;

        std::vector<FileSystemMount> m_mounts;

        std::uint32_t m_limit;
        std::uint64_t m_next = 3;

        std::map<std::uint32_t, Descriptor> m_descriptors;
    };
}
