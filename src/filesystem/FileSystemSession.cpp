#include "filesystem/FileSystemSession.hpp"
#include "filesystem/FileSystemPath.hpp"

#include <algorithm>
#include <limits>
#include <iterator>
#include <set>

namespace nexus::detail
{
    namespace
    {
        // Stable v1 rights bit assignments match Preview 1. The session, not
        // the ABI adapter or storage backend, is the authority for these bits.
        constexpr std::uint64_t Bit(unsigned n)
        {
            return std::uint64_t{ 1 } << n;
        }

        constexpr auto DataSync = Bit(0), Read = Bit(1), Seek = Bit(2), SetFlags = Bit(3),
            Sync = Bit(4), Tell = Bit(5), Write = Bit(6), CreateDir = Bit(9), CreateFile = Bit(10),
            Open = Bit(13), Readdir = Bit(14), RenameSource = Bit(16), RenameTarget = Bit(17),
            PathStat = Bit(18), PathResize = Bit(19), Stat = Bit(21), Resize = Bit(22),
            RemoveDir = Bit(25), Unlink = Bit(26);

        constexpr auto FileRights = Read | Seek | Tell | Write | SetFlags | DataSync | Sync | Stat | Resize;
        constexpr auto DirectoryRights = (
            Open | Readdir | CreateDir | CreateFile | RenameSource |
            RenameTarget | PathStat | PathResize | Stat | RemoveDir | Unlink | Sync | SetFlags
        );

        std::uint64_t Rights(const FileSystemMountRights& mount)
        {
            auto result = Open | PathStat | Stat | Seek | Tell | SetFlags;

            if (mount.read)
            {
                result |= Read;
            }
            if (mount.write)
            {
                result |= Write | Resize | PathResize | Sync | DataSync | SetFlags;
            }
            if (mount.create)
            {
                result |= CreateDir | CreateFile;
            }
            if (mount.remove)
            {
                result |= RemoveDir | Unlink;
            }
            if (mount.rename)
            {
                result |= RenameSource | RenameTarget;
            }
            if (mount.list)
            {
                result |= Readdir;
            }

            return result;
        }

        Error Fail(ErrorCode code)
        {
            return Error{
                code,
                "VFS request rejected."
            };
        }

        Error Denied()
        {
            return Fail(ErrorCode::ServiceCapabilityDenied);
        }

        Error Invalid()
        {
            return Fail(ErrorCode::InvalidServiceRequest);
        }

        Error Budget()
        {
            return Fail(ErrorCode::ServicePolicyDenied);
        }

        Error BadFd()
        {
            return Fail(ErrorCode::FileSystemBadDescriptor);
        }

        void Put(ServicePayload& bytes, std::uint64_t value, unsigned size)
        {
            for (unsigned i = 0; i < size; ++i)
            {
                bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
            }
        }

        struct Reader
        {
            const ServicePayload& bytes;

            std::size_t pos = 0;

            bool Get(std::uint64_t& value, unsigned size)
            {
                if (size > bytes.size() - pos)
                {
                    return false;
                }

                value = 0;

                for (unsigned i = 0; i < size; ++i)
                {
                    value |= static_cast<std::uint64_t>(bytes[pos++]) << (8 * i);
                }

                return true;
            }

            bool U32(std::uint32_t& value)
            {
                std::uint64_t v = 0;
                if (!Get(v, 4))
                {
                    return false;
                }

                value = static_cast<std::uint32_t>(v);

                return true;
            }

            bool String(std::string& value)
            {
                std::uint32_t n = 0;
                if (!U32(n) || n > MaxFsPath || n > bytes.size() - pos)
                {
                    return false;
                }

                value.assign(reinterpret_cast<const char*>(bytes.data() + pos), n);

                pos += n;

                return true;
            }
        };

        Result<ServicePayload> Encode(const FsRequest& request)
        {
            if (
                request.path.size() > MaxFsPath ||
                request.target.size() > MaxFsPath ||
                request.bytes.size() > MaxFsTransfer
            )
            {
                return Invalid();
            }

            ServicePayload payload;
            payload.reserve(48 + request.path.size() + request.target.size() + request.bytes.size());

            Put(payload, request.fd, 4);
            Put(payload, request.other, 4);

            Put(payload, request.a, 8);
            Put(payload, request.b, 8);
            Put(payload, request.c, 8);

            Put(payload, request.flags, 4);

            Put(payload, request.path.size(), 4);
            payload.insert(payload.end(), request.path.begin(), request.path.end());

            Put(payload, request.target.size(), 4);
            payload.insert(payload.end(), request.target.begin(), request.target.end());

            Put(payload, request.bytes.size(), 4);
            payload.insert(payload.end(), request.bytes.begin(), request.bytes.end());

            return payload;
        }

        Result<FsRequest> Decode(const ServicePayload& payload)
        {
            Reader reader{ payload };

            FsRequest     request;
            std::uint32_t size = 0;

            if (
                !reader.U32(request.fd) || !reader.U32(request.other) ||
                !reader.Get(request.a, 8) || !reader.Get(request.b, 8) || !reader.Get(request.c, 8) ||
                !reader.U32(request.flags) || !reader.String(request.path) || !reader.String(request.target) ||
                !reader.U32(size) || size > MaxFsTransfer || size != payload.size() - reader.pos
            )
            {
                return Invalid();
            }

            request.bytes.assign(payload.data() + reader.pos, payload.data() + payload.size());

            return request;
        }

        std::uint8_t Type(FileSystemNodeKind kind)
        {
            return kind == FileSystemNodeKind::Directory ? 3 : 4;
        }

        bool ValidKind(FileSystemNodeKind kind)
        {
            return kind == FileSystemNodeKind::Directory || kind == FileSystemNodeKind::RegularFile;
        }

        // Preserve directory-only suffixes when passing a normalized path to
        // a backend. All parent traversal and ambiguous host spellings fail.
        Result<std::string> SafePath(std::string_view raw)
        {
            auto path = NormalizeFileSystemPath(raw);
            if (!path)
            {
                return path.GetError();
            }

            if (path.Value() != ".")
            {
                if (HasFinalDot(raw))
                {
                    path.Value() += "/.";
                }
                else if (raw.back() == '/')
                {
                    path.Value() += '/';
                }
            }

            return path;
        }

        Result<ServicePayload> StatReply(const FileSystemStat& info)
        {
            if (!ValidKind(info.kind))
            {
                return Fail(ErrorCode::ServiceProviderFailed);
            }

            ServicePayload response;
            response.reserve(64);

            // Wire stat record is fixed-size LE, with synthetic zero times.
            Put(response, 0, 8);
            Put(response, info.inode, 8);

            Put(response, Type(info.kind), 8);
            Put(response, info.links, 8);

            Put(response, info.size, 8);

            Put(response, 0, 8);
            Put(response, 0, 8);
            Put(response, 0, 8);

            return response;
        }
    }

    Result<std::shared_ptr<FileSystemSession>> FileSystemSession::Create(
        const ServiceScope&       scope,
        const WasiCommandOptions& options
    )
    {
        if (
            options.mounts.size() > 64 ||
            options.maxFileDescriptors > 4096 ||
            options.mounts.size() > options.maxFileDescriptors
        )
        {
            return Fail(ErrorCode::FileSystemInvalidConfiguration);
        }

        std::set<std::string> paths;
        for (const auto& mount : options.mounts)
        {
            if (
                !mount.provider ||
                !ValidMountPath(mount.guestPath) ||
                !paths.insert(mount.guestPath).second
            )
            {
                return Fail(ErrorCode::FileSystemInvalidConfiguration);
            }
        }

        auto session = std::shared_ptr<FileSystemSession>(new FileSystemSession(scope, options));
        if (options.mounts.empty())
        {
            return session;
        }

        // The adapter is private to this command scope. A weak capture
        // prevents a cycle through scope/provider/descriptor reservations.
        auto defined = scope.DefineProvider(
            FileSystemService::Id(),
            FileSystemService::Version(),
            [weak = std::weak_ptr<FileSystemSession>(session)](
                const RequestContext& context,
                const ServicePayload& payload
            ) -> Result<ServicePayload>
            {
                auto current = weak.lock();
                if (!current)
                {
                    return Fail(ErrorCode::InvalidState);
                }

                return current->Process(context, payload);
            }
        );

        if (!defined)
        {
            return defined.GetError();
        }

        // Preopens themselves are host-provisioned resources. They reserve
        // quota even if the guest has no capability to discover/use them.
        for (std::size_t i = 0; i < options.mounts.size(); ++i)
        {
            const auto& mount = options.mounts[i];
            const auto  rights = Rights(mount.rights);

            Descriptor descriptor;
            descriptor.mount = i;
            descriptor.kind = FileSystemNodeKind::Directory;
            descriptor.rights = rights & DirectoryRights;
            descriptor.inheriting = rights;
            descriptor.preopen = true;

            auto fd = session->AddDescriptor(std::move(descriptor));
            if (!fd)
            {
                return fd.GetError();
            }

            auto root = mount.provider->Root();
            if (!root)
            {
                return root.GetError();
            }
            if (!root.Value())
            {
                return Fail(ErrorCode::ServiceProviderFailed);
            }

            auto info = mount.provider->Stat(root.Value());
            if (!info)
            {
                return info.GetError();
            }
            if (info.Value().kind != FileSystemNodeKind::Directory)
            {
                return Fail(ErrorCode::FileSystemNotDirectory);
            }

            session->m_descriptors.at(fd.Value()).node = std::move(root).Value();
        }

        return session;
    }

    Result<std::uint32_t> FileSystemSession::AddDescriptor(Descriptor descriptor)
    {
        if (
            m_descriptors.size() >= m_limit ||
            m_next > (std::numeric_limits<std::uint32_t>::max)()
        )
        {
            return Fail(ErrorCode::ResourceLimitExceeded);
        }

        auto lease = m_scope.ReserveResource(FileSystemService::Descriptors());
        if (!lease)
        {
            return lease.GetError();
        }

        descriptor.lease = std::move(lease).Value();

        const auto fd = static_cast<std::uint32_t>(m_next++);
        m_descriptors.emplace(fd, std::move(descriptor));

        return fd;
    }

    Result<ServicePayload> FileSystemSession::Dispatch(FsOp operation, const FsRequest& request)
    {
        // With no explicit mounts there is no filesystem authority, even
        // if the runtime happens to contain another filesystem provider.
        if (m_mounts.empty())
        {
            return BadFd();
        }

        if (operation >= FsOp::Count)
        {
            return Invalid();
        }

        auto payload = Encode(request);
        if (!payload)
        {
            return payload.GetError();
        }

        return m_scope.Dispatch({
            FileSystemService::Id(),
            FileSystemService::Version(),
            FileSystemService::WasiPreview1Frontend(),
            FsOperationNames[static_cast<std::size_t>(operation)],
            std::move(payload).Value()
        });
    }

    Result<ServicePayload> FileSystemSession::Process(const RequestContext& context, const ServicePayload& payload)
    {
        auto identity = m_scope.Identity();
        if (!identity || !(identity.Value() == context.origin))
        {
            return Denied();
        }

        auto decoded = Decode(payload);
        if (!decoded)
        {
            return decoded.GetError();
        }

        const auto& request = decoded.Value();
        const auto  index = std::find(std::begin(FsOperationNames), std::end(FsOperationNames), context.operation);
        if (index == std::end(FsOperationNames))
        {
            return Invalid();
        }

        const auto op = static_cast<FsOp>(index - std::begin(FsOperationNames));
        auto       found = m_descriptors.find(request.fd);
        if (found == m_descriptors.end())
        {
            return BadFd();
        }

        auto& fd = found->second;
        auto& provider = *m_mounts[fd.mount].provider;

        const auto has = [&fd](std::uint64_t rights)
        {
            return (fd.rights & rights) == rights;
        };
        const auto budget = context.effectivePolicy.maxResponseBytes;

        ServicePayload reply;

        const auto directory = [&fd]()
        {
            return fd.kind == FileSystemNodeKind::Directory;
        };
        const auto done = [](Result<void> result) -> Result<ServicePayload>
        {
            if (!result)
            {
                return result.GetError();
            }

            return ServicePayload{};
        };

        switch (op)
        {
        case FsOp::Prestat:
        {
            if (!fd.preopen)
            {
                return BadFd();
            }

            const auto& name = m_mounts[fd.mount].guestPath;
            if (name.size() > budget)
            {
                return Budget();
            }

            return ServicePayload(name.begin(), name.end());
        }
        case FsOp::Close:
            m_descriptors.erase(found);
            return reply;
        case FsOp::Fdstat:
            if (budget < 24)
            {
                return Budget();
            }

            Put(reply, Type(fd.kind), 2);
            Put(reply, fd.flags, 2);
            Put(reply, 0, 4);

            Put(reply, fd.rights, 8);
            Put(reply, fd.inheriting, 8);

            return reply;
        case FsOp::SetRights:
            if ((request.a & ~fd.rights) || (request.b & ~fd.inheriting))
            {
                return Denied();
            }

            fd.rights = request.a;
            fd.inheriting = request.b;

            return reply;
        case FsOp::SetFlags:
            if (!has(SetFlags))
            {
                return Denied();
            }
            if (request.flags & ~5u)
            {
                return Fail(ErrorCode::FileSystemNotSupported);
            }
            if ((request.flags & 1u) && !has(Write))
            {
                return Denied();
            }

            fd.flags = request.flags;

            return reply;
        case FsOp::Open:
        {
            if (!directory())
            {
                return Fail(ErrorCode::FileSystemNotDirectory);
            }
            if (!has(Open) || (request.a & ~fd.inheriting) || (request.b & ~fd.inheriting))
            {
                return Denied();
            }

            const auto oflags = request.flags;
            const auto fdflags = request.c;

            if ((oflags & ~15u) || (fdflags & ~std::uint64_t{ 5 }) || request.other > 1)
            {
                return Fail(ErrorCode::FileSystemNotSupported);
            }

            const bool create = (oflags & 1u) != 0, trunc = (oflags & 8u) != 0;
            if (create && !has(CreateFile))
            {
                return Denied();
            }
            if (trunc && (!has(PathResize) || !(request.a & Write)))
            {
                return Denied();
            }

            // Creation with read-only open is legal; creation authority is
            // separate from the descriptor's later write authority.
            if ((fdflags & 1u) && !(request.a & Write))
            {
                return Denied();
            }
            if ((oflags & 2u) && ((fdflags & 1u) || trunc || create))
            {
                return Invalid();
            }

            auto path = SafePath(request.path);
            if (!path)
            {
                return path.GetError();
            }

            if (budget < 4)
            {
                return Budget();
            }

            reply.reserve(4);

            Descriptor next;
            next.mount = fd.mount;
            next.rights = request.a;
            next.inheriting = request.b;
            next.flags = static_cast<std::uint32_t>(fdflags);

            auto id = AddDescriptor(std::move(next)); // reserve before side effects
            if (!id)
            {
                return id.GetError();
            }

            struct Rollback
            {
                std::map<std::uint32_t, Descriptor>& descriptors;

                std::uint32_t fd;
                bool          committed = false;

                ~Rollback()
                {
                    if (!committed)
                    {
                        descriptors.erase(fd);
                    }
                }
            } rollback{ m_descriptors, id.Value() };

            const FileSystemOpenOptions options{
                create, (oflags & 4u) != 0, trunc, (oflags & 2u) != 0,
                (request.a & Read) != 0, (oflags & 2u) == 0 && (request.a & Write) != 0
            };

            auto node = provider.Open(fd.node, path.Value(), options);
            if (!node)
            {
                return node.GetError();
            }
            if (!node.Value())
            {
                return Fail(ErrorCode::ServiceProviderFailed);
            }

            auto info = provider.Stat(node.Value());
            if (!info)
            {
                return info.GetError();
            }
            if (!ValidKind(info.Value().kind))
            {
                return Fail(ErrorCode::ServiceProviderFailed);
            }

            auto& opened = m_descriptors.at(id.Value());
            opened.node = std::move(node).Value();
            opened.kind = info.Value().kind;
            if (opened.kind == FileSystemNodeKind::Directory && (opened.flags & 1u))
            {
                return Fail(ErrorCode::FileSystemIsDirectory);
            }

            opened.rights &= opened.kind == FileSystemNodeKind::Directory ? DirectoryRights : FileRights;
            if (opened.kind != FileSystemNodeKind::Directory)
            {
                opened.inheriting = 0;
            }

            Put(reply, id.Value(), 4);

            rollback.committed = true;

            return reply;
        }
        case FsOp::Read:
        case FsOp::Pread:
        {
            if (directory())
            {
                return Fail(ErrorCode::FileSystemIsDirectory);
            }

            if (!has(Read | (op == FsOp::Pread ? Seek : 0)))
            {
                return Denied();
            }
            if (request.a > MaxFsTransfer)
            {
                return Invalid();
            }

            const auto offset = op == FsOp::Read ? fd.offset : request.b;
            const auto count = static_cast<std::uint32_t>((std::min)(request.a, static_cast<std::uint64_t>(budget)));
            if (request.a != 0 && count == 0)
            {
                return Budget();
            }

            auto bytes = provider.Read(fd.node, offset, count);
            if (!bytes)
            {
                return bytes.GetError();
            }
            if (
                bytes.Value().size() > count ||
                bytes.Value().size() > (std::numeric_limits<std::uint64_t>::max)() - offset
            )
            {
                return Fail(ErrorCode::ServiceProviderFailed);
            }

            if (op == FsOp::Read)
            {
                fd.offset += bytes.Value().size();
            }

            return std::move(bytes).Value();
        }
        case FsOp::Write:
        case FsOp::Pwrite:
        {
            if (directory())
            {
                return Fail(ErrorCode::FileSystemIsDirectory);
            }
            if (!has(Write | (op == FsOp::Pwrite ? Seek : 0)))
            {
                return Denied();
            }
            if (budget < 4)
            {
                return Budget();
            }

            reply.reserve(4);

            const auto offset = op == FsOp::Write ? fd.offset : request.b;
            const bool append = op == FsOp::Write && (fd.flags & 1u);

            if (request.bytes.empty())
            {
                Put(reply, 0, 4);
                return reply;
            }

            auto result = provider.Write(fd.node, offset, request.bytes, append);
            if (!result)
            {
                return result.GetError();
            }

            if (
                result.Value().count > request.bytes.size() ||
                result.Value().endOffset < result.Value().count ||
                (!append && result.Value().endOffset - result.Value().count != offset)
            )
            {
                return Fail(ErrorCode::ServiceProviderFailed);
            }

            if (op == FsOp::Write)
            {
                fd.offset = result.Value().endOffset;
            }

            Put(reply, result.Value().count, 4);

            return reply;
        }
        case FsOp::Seek:
        case FsOp::Tell:
        {
            if (directory())
            {
                return Fail(ErrorCode::FileSystemNotSupported);
            }
            if (!has(op == FsOp::Seek ? Seek : Tell))
            {
                return Denied();
            }
            if (budget < 8)
            {
                return Budget();
            }

            reply.reserve(8);

            if (op == FsOp::Seek)
            {
                std::uint64_t base = 0;

                if (request.flags == 1)
                {
                    base = fd.offset;
                }
                else if (request.flags == 2)
                {
                    auto info = provider.Stat(fd.node);
                    if (!info)
                    {
                        return info.GetError();
                    }

                    base = info.Value().size;
                }
                else if (request.flags != 0)
                {
                    return Invalid();
                }

                // Signed i64 encoded as two's complement, without signed overflow.
                if (request.a & (std::uint64_t{ 1 } << 63))
                {
                    const auto magnitude = ~request.a + 1;
                    if (magnitude > base)
                    {
                        return Invalid();
                    }

                    fd.offset = base - magnitude;
                }
                else
                {
                    if (request.a > (std::numeric_limits<std::uint64_t>::max)() - base)
                    {
                        return Invalid();
                    }

                    fd.offset = base + request.a;
                }
            }

            Put(reply, fd.offset, 8);

            return reply;
        }
        case FsOp::Stat:
        case FsOp::PathStat:
        {
            if (!has(op == FsOp::Stat ? Stat : PathStat))
            {
                return Denied();
            }
            if (budget < 64)
            {
                return Budget();
            }

            auto node = fd.node;
            if (op == FsOp::PathStat)
            {
                if (!directory())
                {
                    return Fail(ErrorCode::FileSystemNotDirectory);
                }
                if (request.other > 1)
                {
                    return Invalid();
                }

                auto path = SafePath(request.path);
                if (!path)
                {
                    return path.GetError();
                }

                auto opened = provider.Open(fd.node, path.Value(), {});
                if (!opened)
                {
                    return opened.GetError();
                }
                if (!opened.Value())
                {
                    return Fail(ErrorCode::ServiceProviderFailed);
                }

                node = std::move(opened).Value();
            }

            auto info = provider.Stat(node);
            if (!info)
            {
                return info.GetError();
            }

            return StatReply(info.Value());
        }
        case FsOp::Resize:
            if (!has(Resize))
            {
                return Denied();
            }
            return done(provider.Resize(fd.node, request.a));
        case FsOp::Sync:
        case FsOp::Datasync:
            if (!has(op == FsOp::Sync ? Sync : DataSync))
            {
                return Denied();
            }
            return done(provider.Sync(fd.node, op == FsOp::Datasync));
        case FsOp::Readdir:
        {
            if (!directory())
            {
                return Fail(ErrorCode::FileSystemNotDirectory);
            }
            if (!has(Readdir))
            {
                return Denied();
            }
            if (request.a > MaxFsTransfer)
            {
                return Invalid();
            }

            const auto limit = (std::min)(static_cast<std::size_t>(request.a), budget);

            // A policy cap must not look like end-of-directory to libc.
            if (limit != request.a)
            {
                return Budget();
            }
            if (!limit)
            {
                return reply;
            }

            auto entries = provider.List(fd.node);
            if (!entries)
            {
                return entries.GetError();
            }
            if (entries.Value().size() > 65536)
            {
                return Fail(ErrorCode::ServiceProviderFailed);
            }
            if (request.b >= entries.Value().size())
            {
                return reply;
            }

            reply.reserve(limit);

            for (auto i = static_cast<std::size_t>(request.b); i < entries.Value().size(); ++i)
            {
                const auto& entry = entries.Value()[i];
                auto        normalized = NormalizeFileSystemPath(entry.name);
                if (
                    !normalized ||
                    normalized.Value() != entry.name ||
                    entry.name == "." ||
                    entry.name.find('/') != std::string::npos ||
                    !ValidKind(entry.stat.kind)
                )
                {
                    return Fail(ErrorCode::ServiceProviderFailed);
                }

                // dirent wire layout: cookie, inode, name length, type/padding.
                Put(reply, i + 1, 8);
                Put(reply, entry.stat.inode, 8);

                Put(reply, entry.name.size(), 4);
                Put(reply, Type(entry.stat.kind), 4);

                reply.insert(reply.end(), entry.name.begin(), entry.name.end());

                if (reply.size() >= limit)
                {
                    reply.resize(limit);
                    break;
                }
            }

            return reply;
        }
        case FsOp::Mkdir:
        case FsOp::Unlink:
        case FsOp::Rmdir:
        case FsOp::Rename:
        {
            if (!directory())
            {
                return Fail(ErrorCode::FileSystemNotDirectory);
            }

            const auto needed = (
                op == FsOp::Mkdir ? CreateDir :
                op == FsOp::Unlink ? Unlink :
                op == FsOp::Rmdir ? RemoveDir :
                RenameSource
            );
            if (!has(needed))
            {
                return Denied();
            }

            auto path = SafePath(request.path);
            if (!path)
            {
                return path.GetError();
            }

            if (op == FsOp::Mkdir)
            {
                return done(provider.MakeDirectory(fd.node, path.Value()));
            }
            if (op != FsOp::Rename)
            {
                return done(provider.Remove(fd.node, path.Value(), op == FsOp::Rmdir));
            }

            auto target = m_descriptors.find(request.other);
            if (target == m_descriptors.end())
            {
                return BadFd();
            }
            if (target->second.mount != fd.mount)
            {
                return Fail(ErrorCode::FileSystemCrossMount);
            }
            if (target->second.kind != FileSystemNodeKind::Directory)
            {
                return Fail(ErrorCode::FileSystemNotDirectory);
            }
            if (!(target->second.rights & RenameTarget))
            {
                return Denied();
            }

            auto targetPath = SafePath(request.target);
            if (!targetPath)
            {
                return targetPath.GetError();
            }

            return done(provider.Rename(fd.node, path.Value(), target->second.node, targetPath.Value()));
        }
        case FsOp::Count:
            break;
        }

        return Invalid();
    }
}
