#include "wasi/WasiFileSystem.hpp"
#include "filesystem/FileSystemPath.hpp"

namespace nexus::detail
{
    namespace
    {
        WasiErrno MapError(ErrorCode code)
        {
            switch (code)
            {
            case ErrorCode::FileSystemBadDescriptor:
                return WasiErrno::BadFile;
            case ErrorCode::FileSystemInvalidPath:
                return WasiErrno::NotCapable;
            case ErrorCode::FileSystemNotFound:
                return WasiErrno::NotFound;
            case ErrorCode::FileSystemAlreadyExists:
                return WasiErrno::Exists;
            case ErrorCode::FileSystemNotDirectory:
                return WasiErrno::NotDirectory;
            case ErrorCode::FileSystemIsDirectory:
                return WasiErrno::IsDirectory;
            case ErrorCode::FileSystemNotEmpty:
                return WasiErrno::NotEmpty;
            case ErrorCode::FileSystemNoSpace:
                return WasiErrno::NoSpace;
            case ErrorCode::FileSystemFileTooLarge:
                return WasiErrno::FileTooBig;
            case ErrorCode::FileSystemCrossMount:
                return WasiErrno::CrossDevice;
            case ErrorCode::FileSystemNotSupported:
                return WasiErrno::NotSupported;
            case ErrorCode::ResourceLimitExceeded:
                return WasiErrno::TooManyFiles;
            case ErrorCode::InvalidServiceRequest:
                return WasiErrno::Invalid;
            case ErrorCode::ServiceCapabilityDenied:
            case ErrorCode::ServicePolicyDenied:
            case ErrorCode::ServiceQuotaExceeded:
            case ErrorCode::ServiceNotFound:
            case ErrorCode::ServiceFrontendNotFound:
            case ErrorCode::ServiceProviderNotFound:
            case ErrorCode::ServiceContractMismatch:
                return WasiErrno::NotCapable;
            default:
                return WasiErrno::Io;
            }
        }

        WasiErrno Status(bool success)
        {
            return success ? WasiErrno::Success : WasiErrno::Fault;
        }
    }

    WasiErrno InvokeFileSystem(
        FileSystemSession&    session,
        WasiFsCall            call,
        const WasiMemory&     memory,
        const wasmtime_val_t* args
    )
    {
        const auto u32 = [args](unsigned index)
        {
            return static_cast<std::uint32_t>(args[index].of.i32);
        };
        const auto u64 = [args](unsigned index)
        {
            return static_cast<std::uint64_t>(args[index].of.i64);
        };

        if (call == WasiFsCall::Unsupported)
        {
            return WasiErrno::NotSupported;
        }

        FsRequest request;
        request.fd = u32(0);

        const auto send = [&](FsOp op)
        {
            return session.Dispatch(op, request);
        };
        const auto simple = [&](FsOp op)
        {
            auto result = send(op);
            return result ? WasiErrno::Success : MapError(result.GetError().Code());
        };
        const auto fixed = [&](FsOp op, std::uint32_t out, std::size_t size)
        {
            if (!memory.Contains(out, size))
            {
                return WasiErrno::Fault;
            }

            auto result = send(op);
            if (!result)
            {
                return MapError(result.GetError().Code());
            }

            if (result.Value().size() != size)
            {
                return WasiErrno::Io;
            }

            return Status(memory.WriteBytes(out, result.Value()));
        };
        const auto path = [&](unsigned ptr, unsigned length, std::string& target)
        {
            if (u32(length) > MaxFsPath)
            {
                return WasiErrno::TooBig;
            }

            return Status(memory.ReadString(u32(ptr), u32(length), target));
        };

        // Preserve the established stdio behavior. Filesystem-only operations
        // cannot turn the command's stdio descriptors into storage handles.
        if (request.fd < 3)
        {
            if (
                call == WasiFsCall::Stat ||
                call == WasiFsCall::SetFlags ||
                call == WasiFsCall::SetRights
            )
            {
                return WasiErrno::NotCapable;
            }

            return WasiErrno::BadFile;
        }

        switch (call)
        {
        case WasiFsCall::Prestat:
        case WasiFsCall::PrestatName:
        {
            const auto out = u32(1);
            const auto size = call == WasiFsCall::Prestat ? 8u : u32(2);
            if (size > MaxFsPath)
            {
                return WasiErrno::TooBig;
            }

            if (!memory.Contains(out, size))
            {
                return WasiErrno::Fault;
            }

            auto result = send(FsOp::Prestat);
            if (!result)
            {
                return MapError(result.GetError().Code());
            }

            const auto& name = result.Value();
            if (name.size() > MaxFsPath)
            {
                return WasiErrno::Io;
            }

            if (call == WasiFsCall::Prestat)
            {
                return Status(
                    memory.WriteU32(out, 0) &&
                    memory.WriteU32(static_cast<std::uint64_t>(out) + 4, static_cast<std::uint32_t>(name.size()))
                );
            }

            if (name.size() > size)
            {
                return WasiErrno::Invalid;
            }

            return Status(memory.WriteBytes(out, name));
        }
        case WasiFsCall::Open:
        {
            auto status = path(2, 3, request.path);
            if (status != WasiErrno::Success)
            {
                return status;
            }

            request.other = u32(1);
            request.flags = u32(4);

            request.a = u64(5);
            request.b = u64(6);
            request.c = u32(7);

            return fixed(FsOp::Open, u32(8), 4);
        }
        case WasiFsCall::Close:
            return simple(FsOp::Close);
        case WasiFsCall::Fdstat:
            return fixed(FsOp::Fdstat, u32(1), 24);
        case WasiFsCall::SetRights:
            request.a = u64(1);
            request.b = u64(2);

            return simple(FsOp::SetRights);
        case WasiFsCall::SetFlags:
            request.flags = u32(1);
            return simple(FsOp::SetFlags);
        case WasiFsCall::Read:
        case WasiFsCall::Pread:
        {
            const auto out = u32(call == WasiFsCall::Read ? 3 : 4);

            std::uint32_t          count = 0;
            std::vector<WasiIovec> entries;

            auto status = memory.GetWritableIovecs(u32(1), u32(2), out, entries, count);
            if (status != WasiErrno::Success)
            {
                return status;
            }

            request.a = count;

            if (call == WasiFsCall::Pread)
            {
                request.b = u64(3);
            }

            auto result = send(call == WasiFsCall::Read ? FsOp::Read : FsOp::Pread);
            if (!result)
            {
                return MapError(result.GetError().Code());
            }
            if (result.Value().size() > count)
            {
                return WasiErrno::Io;
            }

            return Status(memory.WriteIovecs(entries, out, result.Value()));
        }
        case WasiFsCall::Write:
        case WasiFsCall::Pwrite:
        {
            const auto out = u32(call == WasiFsCall::Write ? 3 : 4);
            auto       status = memory.ReadIovecs(u32(1), u32(2), out, request.bytes);
            if (status != WasiErrno::Success)
            {
                return status;
            }

            if (call == WasiFsCall::Pwrite)
            {
                request.b = u64(3);
            }

            return fixed(call == WasiFsCall::Write ? FsOp::Write : FsOp::Pwrite, out, 4);
        }
        case WasiFsCall::Seek:
            request.a = u64(1);
            request.flags = u32(2);

            return fixed(FsOp::Seek, u32(3), 8);
        case WasiFsCall::Tell:
            return fixed(FsOp::Tell, u32(1), 8);
        case WasiFsCall::Stat:
            return fixed(FsOp::Stat, u32(1), 64);
        case WasiFsCall::PathStat:
        {
            auto status = path(2, 3, request.path);
            if (status != WasiErrno::Success)
            {
                return status;
            }

            request.other = u32(1);

            return fixed(FsOp::PathStat, u32(4), 64);
        }
        case WasiFsCall::Resize:
            request.a = u64(1);
            return simple(FsOp::Resize);
        case WasiFsCall::Sync:
            return simple(FsOp::Sync);
        case WasiFsCall::Datasync:
            return simple(FsOp::Datasync);
        case WasiFsCall::Readdir:
        {
            request.a = u32(2);
            request.b = u64(3);

            if (request.a > MaxFsTransfer)
            {
                return WasiErrno::TooBig;
            }
            if (!memory.Contains(u32(1), request.a) || !memory.Contains(u32(4), 4))
            {
                return WasiErrno::Fault;
            }

            auto result = send(FsOp::Readdir);
            if (!result)
            {
                return MapError(result.GetError().Code());
            }
            if (result.Value().size() > request.a)
            {
                return WasiErrno::Io;
            }

            return Status(
                memory.WriteBytes(u32(1), result.Value()) &&
                memory.WriteU32(u32(4), static_cast<std::uint32_t>(result.Value().size()))
            );
        }
        case WasiFsCall::Mkdir:
        case WasiFsCall::Unlink:
        case WasiFsCall::Rmdir:
        case WasiFsCall::Rename:
        {
            auto status = path(1, 2, request.path);
            if (status != WasiErrno::Success)
            {
                return status;
            }

            if (call == WasiFsCall::Rename)
            {
                request.other = u32(3);
                status = path(4, 5, request.target);

                if (status != WasiErrno::Success)
                {
                    return status;
                }

                return simple(FsOp::Rename);
            }

            return simple(
                call == WasiFsCall::Mkdir ? FsOp::Mkdir :
                call == WasiFsCall::Unlink ? FsOp::Unlink :
                FsOp::Rmdir
            );
        }
        case WasiFsCall::Unsupported:
            break;
        }

        return WasiErrno::NotSupported;
    }
}
