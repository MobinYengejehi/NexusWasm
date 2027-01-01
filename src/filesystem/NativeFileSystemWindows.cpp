#if defined(_WIN32)

#include "filesystem/NativeFileSystemBackend.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>

namespace nexus::detail
{
    namespace
    {
        Error OsError(DWORD error = ::GetLastError())
        {
            switch (error)
            {
            case ERROR_FILE_NOT_FOUND:
            case ERROR_PATH_NOT_FOUND:
            case ERROR_DELETE_PENDING:
                return NativeFsError(ErrorCode::FileSystemNotFound);
            case ERROR_ALREADY_EXISTS:
            case ERROR_FILE_EXISTS:
                return NativeFsError(ErrorCode::FileSystemAlreadyExists);
            case ERROR_DIRECTORY:
                return NativeFsError(ErrorCode::FileSystemNotDirectory);
            case ERROR_DIR_NOT_EMPTY:
                return NativeFsError(ErrorCode::FileSystemNotEmpty);
            case ERROR_DISK_FULL:
            case ERROR_HANDLE_DISK_FULL:
                return NativeFsError(ErrorCode::FileSystemNoSpace);
            case ERROR_FILE_TOO_LARGE:
                return NativeFsError(ErrorCode::FileSystemFileTooLarge);
            case ERROR_INVALID_HANDLE:
                return NativeFsError(ErrorCode::FileSystemBadDescriptor);
            case ERROR_NOT_SAME_DEVICE:
                return NativeFsError(ErrorCode::FileSystemCrossMount);
            case ERROR_ACCESS_DENIED:
            case ERROR_SHARING_VIOLATION:
            case ERROR_LOCK_VIOLATION:
            case ERROR_CANT_ACCESS_FILE:
            case ERROR_WRITE_PROTECT:
            case ERROR_PRIVILEGE_NOT_HELD:
                return NativeFsError(ErrorCode::ServiceCapabilityDenied);
            case ERROR_NOT_SUPPORTED:
            case ERROR_INVALID_FUNCTION:
            case ERROR_INVALID_PARAMETER:
                return NativeFsError(ErrorCode::FileSystemNotSupported);
            default:
                return NativeFsError(ErrorCode::ServiceProviderFailed);
            }
        }

        class Handle final
        {
        public:
            explicit Handle(HANDLE value = INVALID_HANDLE_VALUE):
                m_handle(value)
            {}

            Handle(Handle&& other) noexcept:
                m_handle(std::exchange(other.m_handle, INVALID_HANDLE_VALUE))
            {}

            Handle& operator=(Handle&& other) noexcept
            {
                if (this != &other)
                {
                    if (*this)
                    {
                        ::CloseHandle(m_handle);
                    }

                    m_handle = std::exchange(other.m_handle, INVALID_HANDLE_VALUE);
                }

                return *this;
            }

            Handle(const Handle&) = delete;
            Handle& operator=(const Handle&) = delete;

            ~Handle()
            {
                if (*this)
                {
                    ::CloseHandle(m_handle);
                }
            }

            HANDLE Get() const
            {
                return m_handle;
            }

            explicit operator bool() const
            {
                return m_handle != INVALID_HANDLE_VALUE && m_handle != nullptr;
            }

        private:
            HANDLE m_handle;
        };

        // User-mode NT APIs provide directory-handle-relative operations.
        // Resolve once from the already loaded Windows system DLL; no new
        // runtime dependency or Guest-controlled DLL search.
        struct NtApi final
        {
            using CreateFn = NTSTATUS (NTAPI*)(
                PHANDLE,
                ACCESS_MASK,
                POBJECT_ATTRIBUTES,
                PIO_STATUS_BLOCK,
                PLARGE_INTEGER,
                ULONG,
                ULONG,
                ULONG,
                ULONG,
                PVOID,
                ULONG
            );

            // The final argument is the NT FILE_INFORMATION_CLASS (32-bit ABI).
            // Some SDK headers omit the modern enum members; use its ABI-sized
            // integer representation rather than an out-of-range C++ enum.
            using SetFn = NTSTATUS (NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
            using ErrorFn = ULONG (NTAPI*)(NTSTATUS);

            CreateFn create = nullptr;
            SetFn    set = nullptr;
            ErrorFn  error = nullptr;
        };

        const NtApi& Api()
        {
            static const auto api = []
            {
                NtApi result;

                const auto module = ::GetModuleHandleW(L"ntdll.dll");
                if (!module)
                {
                    return result;
                }

                // Windows FARPROC has no portable function-pointer conversion;
                // copy its representation rather than using a warning-prone cast.
                auto load = [&](auto& target, const char* name)
                {
                    auto address = ::GetProcAddress(module, name);
                    static_assert(sizeof(target) == sizeof(address));

                    std::memcpy(&target, &address, sizeof(target));
                };

                load(result.create, "NtCreateFile");
                load(result.set, "NtSetInformationFile");
                load(result.error, "RtlNtStatusToDosError");

                return result;
            }();

            return api;
        }

        Error NtError(NTSTATUS status)
        {
            // STATUS_REPARSE_POINT_ENCOUNTERED, STATUS_STOPPED_ON_SYMLINK,
            // STATUS_IO_REPARSE_TAG_NOT_HANDLED and STATUS_REPARSE_POINT_NOT_RESOLVED.
            const auto code = static_cast<std::uint32_t>(status);

            if (
                code == 0xc000050bu || code == 0x8000002du ||
                code == 0xc0000279u || code == 0xc0000280u
            )
            {
                return NativeFsError(ErrorCode::ServiceCapabilityDenied);
            }
            if (code == 0xc00000bau)
            {
                return NativeFsError(ErrorCode::FileSystemIsDirectory);
            }
            if (code == 0xc0000103u)
            {
                return NativeFsError(ErrorCode::FileSystemNotDirectory);
            }

            return (
                Api().error ?
                OsError(Api().error(status)) :
                NativeFsError(ErrorCode::ServiceProviderFailed)
            );
        }

        // Private constants from documented NT create/open and set-info ABI.
        constexpr ULONG       NtOpen = 1, NtCreate = 2;
        constexpr ULONG       DirectoryFile = 0x00000001u;
        constexpr ULONG       NonDirectoryFile = 0x00000040u;
        constexpr ULONG       Synchronous = 0x00000020u;
        constexpr ULONG       OpenReparsePoint = 0x00200000u;
        constexpr ULONG       CaseInsensitive = 0x00000040u;
        constexpr ULONG       DontReparse = 0x00001000u;
        constexpr ULONG       Share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        constexpr ACCESS_MASK MetadataAccess = FILE_READ_ATTRIBUTES | SYNCHRONIZE;
        constexpr ACCESS_MASK DirectoryAccess = MetadataAccess | FILE_LIST_DIRECTORY | FILE_TRAVERSE;
        constexpr ULONG       DispositionEx = 64;
        constexpr ULONG       RenameEx = 65;

        Result<std::wstring> WideName(std::string_view name)
        {
            // The common grammar already forbids colon, slash, dot-dot and
            // backslash. Reject Win32 aliasing/trailing-dot/device spellings too.
            if (
                name.empty() || name == "." || name == ".." ||
                name.back() == '.' || name.back() == ' ' || name.size() > 255 ||
                name.find_first_of("\\/:*?\"<>|") != std::string_view::npos ||
                name.find('\0') != std::string_view::npos
            )
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            for (const unsigned char c : name)
            {
                if (c < 32)
                {
                    return NativeFsError(ErrorCode::FileSystemInvalidPath);
                }
            }

            std::string stem(name.substr(0, name.find('.')));
            for (auto& c : stem)
            {
                if (c >= 'a' && c <= 'z')
                {
                    c = static_cast<char>(c - 'a' + 'A');
                }
            }

            if (
                stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
                stem == "CONIN$" || stem == "CONOUT$" ||
                (
                    stem.size() == 4 &&
                    (stem.substr(0, 3) == "COM" || stem.substr(0, 3) == "LPT") &&
                    stem[3] >= '0' && stem[3] <= '9'
                )
            )
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            const auto count = ::MultiByteToWideChar(
                CP_UTF8,
                MB_ERR_INVALID_CHARS,
                name.data(),
                static_cast<int>(name.size()),
                nullptr,
                0
            );
            if (count <= 0)
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            std::wstring result(static_cast<std::size_t>(count), L'\0');
            if (::MultiByteToWideChar(
                CP_UTF8,
                MB_ERR_INVALID_CHARS,
                name.data(),
                static_cast<int>(name.size()),
                result.data(),
                count
            ) != count)
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            // NT APIs do not interpret DOS aliases, but reject superscript
            // 1/2/3 COM/LPT names too for a portable, unambiguous grammar.
            auto wideStem = result.substr(0, result.find(L'.'));
            for (auto& c : wideStem)
            {
                if (c >= L'a' && c <= L'z')
                {
                    c = static_cast<wchar_t>(c - L'a' + L'A');
                }
            }

            if (
                wideStem.size() == 4 &&
                (
                    wideStem.substr(0, 3) == L"COM" ||
                    wideStem.substr(0, 3) == L"LPT"
                ) &&
                (
                    wideStem[3] == L'\x00b9' ||
                    wideStem[3] == L'\x00b2' ||
                    wideStem[3] == L'\x00b3'
                )
            )
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            return result;
        }

        Result<std::string> Utf8Name(const wchar_t* name, int count)
        {
            if (count <= 0 || count > 255)
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            const auto size = ::WideCharToMultiByte(
                CP_UTF8,
                WC_ERR_INVALID_CHARS,
                name,
                count,
                nullptr,
                0,
                nullptr,
                nullptr
            );
            if (size <= 0 || size > 255)
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            std::string result(static_cast<std::size_t>(size), '\0');
            if (::WideCharToMultiByte(
                CP_UTF8,
                WC_ERR_INVALID_CHARS,
                name,
                count,
                result.data(),
                size,
                nullptr,
                nullptr
            ) != size)
            {
                return NativeFsError(ErrorCode::FileSystemInvalidPath);
            }

            return result;
        }

        Result<Handle> OpenChild(
            HANDLE              parent,
            const std::wstring& name,
            ACCESS_MASK         access,
            ULONG               disposition = NtOpen,
            ULONG               options = 0,
            ULONG               sharing = Share
        )
        {
            if (!Api().create)
            {
                return NativeFsError(ErrorCode::FileSystemNotSupported);
            }

            const auto bytes = static_cast<USHORT>(name.size() * sizeof(wchar_t));

            UNICODE_STRING string{};
            string.Length = bytes;
            string.MaximumLength = bytes;
            string.Buffer = const_cast<PWSTR>(name.data());

            OBJECT_ATTRIBUTES attributes{};
            attributes.Length = sizeof(attributes);
            attributes.RootDirectory = parent;
            attributes.ObjectName = &string;
            attributes.Attributes = CaseInsensitive | DontReparse;

            IO_STATUS_BLOCK io{};
            HANDLE          raw = nullptr;

            // Exclusive create cannot follow an existing reparse point.
            const ULONG flags = Synchronous | options | (disposition == NtOpen ? OpenReparsePoint : 0u);
            const auto  status = Api().create(
                &raw,
                access,
                &attributes,
                &io,
                nullptr,
                FILE_ATTRIBUTE_NORMAL,
                sharing,
                disposition,
                flags,
                nullptr,
                0
            );

            Handle result(raw);

            if (status < 0)
            {
                return NtError(status);
            }
            if (!result)
            {
                return NativeFsError(ErrorCode::ServiceProviderFailed);
            }

            return result;
        }

        std::uint64_t TimeNs(LARGE_INTEGER value)
        {
            constexpr std::int64_t Epoch = 116444736000000000ll;
            if (value.QuadPart < Epoch)
            {
                return 0;
            }

            const auto ticks = static_cast<std::uint64_t>(value.QuadPart - Epoch);

            return ticks > (std::numeric_limits<std::uint64_t>::max)() / 100u ? 0 : ticks * 100u;
        }

        Result<FileSystemStat> Info(HANDLE handle)
        {
            if (::GetFileType(handle) != FILE_TYPE_DISK)
            {
                return NativeFsError(ErrorCode::ServiceCapabilityDenied);
            }

            FILE_ATTRIBUTE_TAG_INFO    tag{};
            FILE_STANDARD_INFO         standard{};
            FILE_BASIC_INFO            basic{};
            BY_HANDLE_FILE_INFORMATION byHandle{};
            if (
                !::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag)) ||
                !::GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard)) ||
                !::GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) ||
                !::GetFileInformationByHandle(handle, &byHandle)
            )
            {
                return OsError();
            }

            if (
                (tag.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) ||
                (!standard.Directory && standard.NumberOfLinks > 1)
            )
            {
                return NativeFsError(
                    ErrorCode::ServiceCapabilityDenied,
                    "Reparse points and hard links are not allowed."
                );
            }

            return FileSystemStat{
                standard.Directory ? FileSystemNodeKind::Directory : FileSystemNodeKind::RegularFile,
                (static_cast<std::uint64_t>(byHandle.nFileIndexHigh) << 32) | byHandle.nFileIndexLow,
                (
                    standard.Directory || standard.EndOfFile.QuadPart < 0 ? 0u :
                    static_cast<std::uint64_t>(standard.EndOfFile.QuadPart)
                ),
                standard.NumberOfLinks,
                byHandle.dwVolumeSerialNumber,
                TimeNs(basic.LastAccessTime),
                TimeNs(basic.LastWriteTime),
                TimeNs(basic.ChangeTime)
            };
        }

        bool SameObject(const FileSystemStat& a, const FileSystemStat& b)
        {
            return a.kind == b.kind && a.device == b.device && a.inode == b.inode;
        }

        struct Owner final
        {
            std::uint64_t device;
        };

        struct Node final : FileSystemNode
        {
            std::shared_ptr<Owner> owner;
            Handle                 handle;

            bool directory;
            bool readable;
            bool writable;

            Node(std::shared_ptr<Owner> owner, Handle handle, bool dir, bool read, bool write):
                owner(std::move(owner)),
                handle(std::move(handle)),
                directory(dir),
                readable(read),
                writable(write)
            {}
        };

        struct Parent final
        {
            // Retain every traversed handle through mutation. All opens are
            // relative to a verified directory, never path concatenations.
            std::vector<Handle> chain;
            HANDLE              base = INVALID_HANDLE_VALUE;
            std::wstring        name;

            HANDLE Get() const
            {
                return chain.empty() ? base : chain.back().Get();
            }
        };

        Result<Parent> OpenParent(HANDLE base, std::uint64_t device, const std::string& path)
        {
            Parent parent;
            parent.base = base;

            std::string_view remaining(path);

            for (;;)
            {
                const auto slash = remaining.find('/');
                auto       name = WideName(remaining.substr(0, slash));
                if (!name)
                {
                    return name.GetError();
                }

                if (slash == std::string_view::npos)
                {
                    parent.name = std::move(name).Value();
                    return parent;
                }

                auto child = OpenChild(parent.Get(), name.Value(), DirectoryAccess);
                if (!child)
                {
                    return child.GetError();
                }

                auto info = Info(child.Value().Get());
                if (!info)
                {
                    return info.GetError();
                }

                if (info.Value().kind != FileSystemNodeKind::Directory)
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }

                if (info.Value().device != device)
                {
                    return NativeFsError(ErrorCode::FileSystemCrossMount);
                }

                parent.chain.push_back(std::move(child).Value());

                remaining.remove_prefix(slash + 1);
            }
        }

        Result<void> SetPosition(HANDLE handle, std::uint64_t offset)
        {
            if (offset > 0x7fffffffffffffffull)
            {
                return NativeFsError(ErrorCode::FileSystemFileTooLarge);
            }

            LARGE_INTEGER value{};
            value.QuadPart = static_cast<LONGLONG>(offset);

            if (!::SetFilePointerEx(handle, value, nullptr, FILE_BEGIN))
            {
                return OsError();
            }

            return {};
        }

        Result<void> SetSize(HANDLE handle, std::uint64_t size)
        {
            if (size > 0x7fffffffffffffffull)
            {
                return NativeFsError(ErrorCode::FileSystemFileTooLarge);
            }

            FILE_END_OF_FILE_INFO info{};
            info.EndOfFile.QuadPart = static_cast<LONGLONG>(size);

            if (!::SetFileInformationByHandle(handle, FileEndOfFileInfo, &info, sizeof(info)))
            {
                return OsError();
            }

            return {};
        }

        Result<void> SetNt(HANDLE handle, ULONG type, void* buffer, ULONG size)
        {
            if (!Api().set)
            {
                return NativeFsError(ErrorCode::FileSystemNotSupported);
            }

            IO_STATUS_BLOCK io{};

            const auto status = Api().set(handle, &io, buffer, size, type);
            if (status < 0)
            {
                return NtError(status);
            }

            return {};
        }

        class WindowsBackend final : public IFileSystemProvider
        {
        public:
            WindowsBackend(Handle root, std::uint64_t device, NativeFileSystemLimits limits):
                m_owner(std::make_shared<Owner>(Owner{ device })),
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
                const std::lock_guard lock(NativeFileSystemMutex());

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

                if (normalized.Value() == ".")
                {
                    if (options.create && options.exclusive)
                    {
                        return NativeFsError(ErrorCode::FileSystemAlreadyExists);
                    }

                    if (options.create || options.write || options.truncate)
                    {
                        return NativeFsError(ErrorCode::FileSystemIsDirectory);
                    }

                    return FileSystemNodePtr(base.Value());
                }

                auto parent = OpenParent(base.Value()->handle.Get(), m_owner->device, normalized.Value());
                if (!parent)
                {
                    return parent.GetError();
                }

                auto&             p = parent.Value();
                const ACCESS_MASK access = (
                    MetadataAccess |
                    (options.read ? FILE_READ_DATA : 0u) |
                    (options.write ? (FILE_WRITE_DATA | FILE_APPEND_DATA) : 0u)
                );

                auto pinned = OpenChild(p.Get(), p.name, MetadataAccess);
                if (!pinned)
                {
                    if (!options.create || pinned.GetError().Code() != ErrorCode::FileSystemNotFound)
                    {
                        return pinned.GetError();
                    }

                    auto created = OpenChild(p.Get(), p.name, access, NtCreate, NonDirectoryFile);
                    if (!created)
                    {
                        return created.GetError();
                    }

                    auto info = CheckedInfo(created.Value().Get());
                    if (!info)
                    {
                        return info.GetError();
                    }

                    return FileSystemNodePtr(std::make_shared<Node>(
                        m_owner,
                        std::move(created).Value(),
                        false,
                        options.read,
                        options.write
                    ));
                }

                if (options.create && options.exclusive)
                {
                    return NativeFsError(ErrorCode::FileSystemAlreadyExists);
                }

                auto info = CheckedInfo(pinned.Value().Get());
                if (!info)
                {
                    return info.GetError();
                }

                const bool dir = info.Value().kind == FileSystemNodeKind::Directory;
                if (mustBeDirectory && !dir)
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }

                if (dir && (options.write || options.create || options.truncate))
                {
                    return NativeFsError(ErrorCode::FileSystemIsDirectory);
                }

                if (!dir && !options.read && !options.write)
                {
                    return FileSystemNodePtr(std::make_shared<Node>(
                        m_owner,
                        std::move(pinned).Value(),
                        false,
                        false,
                        false
                    ));
                }

                // No destructive disposition: validate the exact opened object,
                // same volume/type/id before any truncate or data access.
                auto opened = OpenChild(p.Get(), p.name, dir ? DirectoryAccess : access);
                if (!opened)
                {
                    return opened.GetError();
                }

                auto current = CheckedInfo(opened.Value().Get());
                if (!current)
                {
                    return current.GetError();
                }

                if (!SameObject(info.Value(), current.Value()))
                {
                    return NativeFsError(ErrorCode::ServiceCapabilityDenied);
                }

                if (options.truncate)
                {
                    auto resized = SetSize(opened.Value().Get(), 0);
                    if (!resized)
                    {
                        return resized.GetError();
                    }
                }

                return FileSystemNodePtr(std::make_shared<Node>(
                    m_owner,
                    std::move(opened).Value(),
                    dir,
                    !dir && options.read,
                    !dir && options.write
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

                return CheckedInfo(checked.Value()->handle.Get());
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

                if (count > MaxFsTransfer)
                {
                    return NativeFsError(ErrorCode::FileSystemFileTooLarge);
                }

                auto handle = checked.Value()->handle.Get();
                auto positioned = SetPosition(handle, offset);
                if (!positioned)
                {
                    return positioned.GetError();
                }

                ServicePayload bytes(count);
                if (!count)
                {
                    return bytes;
                }

                DWORD read = 0;
                if (!::ReadFile(handle, bytes.data(), count, &read, nullptr))
                {
                    if (::GetLastError() == ERROR_HANDLE_EOF)
                    {
                        return ServicePayload{};
                    }

                    return OsError();
                }

                bytes.resize(read);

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

                auto handle = checked.Value()->handle.Get();
                if (append)
                {
                    auto info = CheckedInfo(handle);
                    if (!info)
                    {
                        return info.GetError();
                    }

                    offset = info.Value().size;
                }

                if (
                    offset > m_limits.maxFileBytes ||
                    bytes.size() > MaxFsTransfer ||
                    bytes.size() > m_limits.maxFileBytes - offset
                )
                {
                    return NativeFsError(ErrorCode::FileSystemFileTooLarge);
                }

                if (bytes.empty())
                {
                    return FileSystemWriteResult{ 0, offset };
                }

                auto positioned = SetPosition(handle, offset);
                if (!positioned)
                {
                    return positioned.GetError();
                }

                DWORD written = 0;
                if (!::WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr))
                {
                    return OsError();
                }

                return FileSystemWriteResult{ written, offset + written };
            }

            Result<void> Resize(const FileSystemNodePtr& node, std::uint64_t size) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto checked = DataNode(node, true);
                if (!checked)
                {
                    return checked.GetError();
                }

                if (size > m_limits.maxFileBytes)
                {
                    return NativeFsError(ErrorCode::FileSystemFileTooLarge);
                }

                return SetSize(checked.Value()->handle.Get(), size);
            }

            Result<void> Sync(const FileSystemNodePtr& node, bool) override
            {
                std::lock_guard lock(NativeFileSystemMutex());

                auto checked = Checked(node);
                if (!checked)
                {
                    return checked.GetError();
                }

                // Windows does not provide portable directory fsync.
                if (checked.Value()->directory)
                {
                    return NativeFsError(ErrorCode::FileSystemNotSupported);
                }

                if (!::FlushFileBuffers(checked.Value()->handle.Get()))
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

                const auto handle = base.Value()->handle.Get();

                // Directory queries operate on the verified handle. Restart
                // each bounded snapshot rather than using a pathname wildcard.
                alignas(FILE_ID_BOTH_DIR_INFO) std::array<std::uint8_t, 64 * 1024> buffer{};

                std::vector<FileSystemDirectoryEntry> result;

                bool          first = true;
                std::uint32_t visited = 0;
                for (;;)
                {
                    buffer.fill(0);
                    if (!::GetFileInformationByHandleEx(
                        handle,
                        first ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo,
                        buffer.data(),
                        static_cast<DWORD>(buffer.size())
                    ))
                    {
                        if (::GetLastError() == ERROR_NO_MORE_FILES)
                        {
                            break;
                        }

                        return OsError();
                    }

                    first = false;

                    std::size_t    pos = 0;
                    constexpr auto headerBytes = offsetof(FILE_ID_BOTH_DIR_INFO, FileName);
                    for (;;)
                    {
                        if (headerBytes > buffer.size() - pos)
                        {
                            return NativeFsError(ErrorCode::ServiceProviderFailed);
                        }

                        FILE_ID_BOTH_DIR_INFO entry{};
                        std::memcpy(&entry, buffer.data() + pos, headerBytes);

                        if (
                            !entry.FileNameLength ||
                            entry.FileNameLength % sizeof(wchar_t) ||
                            entry.FileNameLength > buffer.size() - pos - headerBytes
                        )
                        {
                            return NativeFsError(ErrorCode::ServiceProviderFailed);
                        }

                        const auto count = entry.FileNameLength / sizeof(wchar_t);
                        if (count <= 255)
                        {
                            std::wstring name(count, L'\0');
                            std::memcpy(name.data(), buffer.data() + pos + headerBytes, entry.FileNameLength);

                            if (name != L"." && name != L"..")
                            {
                                if (++visited > m_limits.maxDirectoryEntries)
                                {
                                    return NativeFsError(ErrorCode::FileSystemNoSpace);
                                }

                                auto utf8 = Utf8Name(name.data(), static_cast<int>(name.size()));
                                if (utf8 && WideName(utf8.Value()) && !(entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                                {
                                    auto child = OpenChild(handle, name, MetadataAccess);
                                    if (child)
                                    {
                                        auto info = CheckedInfo(child.Value().Get());
                                        if (info)
                                        {
                                            result.push_back({ std::move(utf8).Value(), info.Value() });
                                        }
                                    }
                                }
                            }
                        }
                        else if (++visited > m_limits.maxDirectoryEntries)
                        {
                            return NativeFsError(ErrorCode::FileSystemNoSpace);
                        }

                        if (entry.NextEntryOffset == 0)
                        {
                            break;
                        }
                        if (
                            entry.NextEntryOffset < headerBytes + entry.FileNameLength ||
                            entry.NextEntryOffset > buffer.size() - pos
                        )
                        {
                            return NativeFsError(ErrorCode::ServiceProviderFailed);
                        }

                        pos += entry.NextEntryOffset;
                    }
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

                auto parent = OpenParent(base.Value()->handle.Get(), m_owner->device, normalized.Value());
                if (!parent)
                {
                    return parent.GetError();
                }

                auto created = OpenChild(parent.Value().Get(), parent.Value().name, DirectoryAccess, NtCreate, DirectoryFile);
                if (!created)
                {
                    return created.GetError();
                }

                auto info = CheckedInfo(created.Value().Get());
                if (!info)
                {
                    return info.GetError();
                }

                if (info.Value().kind != FileSystemNodeKind::Directory)
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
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

                auto parent = OpenParent(base.Value()->handle.Get(), m_owner->device, normalized.Value());
                if (!parent)
                {
                    return parent.GetError();
                }

                auto child = OpenChild(parent.Value().Get(), parent.Value().name, MetadataAccess | DELETE);
                if (!child)
                {
                    return child.GetError();
                }

                auto info = CheckedInfo(child.Value().Get());
                if (!info)
                {
                    return info.GetError();
                }

                const bool dir = info.Value().kind == FileSystemNodeKind::Directory;
                if ((directoryOnly || NativeDirectoryRequired(path)) && !dir)
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }
                if (!directoryOnly && dir)
                {
                    return NativeFsError(ErrorCode::FileSystemIsDirectory);
                }

                // FILE_DISPOSITION_DELETE | FILE_DISPOSITION_POSIX_SEMANTICS
                // Existing handles retain identity; unsupported volumes fail closed.
                ULONG flags = 3;

                return SetNt(child.Value().Get(), DispositionEx, &flags, sizeof(flags));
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

                auto from = OpenParent(src.Value()->handle.Get(), m_owner->device, sourcePath.Value());
                if (!from)
                {
                    return from.GetError();
                }

                auto to = OpenParent(dst.Value()->handle.Get(), m_owner->device, targetPath.Value());
                if (!to)
                {
                    return to.GetError();
                }

                auto& a = from.Value();
                auto& b = to.Value();
                auto  child = OpenChild(a.Get(), a.name, MetadataAccess | DELETE);
                if (!child)
                {
                    return child.GetError();
                }

                auto si = CheckedInfo(child.Value().Get());
                if (!si)
                {
                    return si.GetError();
                }

                if (
                    (NativeDirectoryRequired(source) || NativeDirectoryRequired(target)) &&
                    si.Value().kind != FileSystemNodeKind::Directory
                )
                {
                    return NativeFsError(ErrorCode::FileSystemNotDirectory);
                }

                auto existing = OpenChild(b.Get(), b.name, MetadataAccess);
                if (existing)
                {
                    auto ti = CheckedInfo(existing.Value().Get());
                    if (!ti)
                    {
                        return ti.GetError();
                    }

                    if (SameObject(si.Value(), ti.Value()))
                    {
                        return {};
                    }

                    if (ti.Value().kind != si.Value().kind)
                    {
                        return NativeFsError(
                            ti.Value().kind == FileSystemNodeKind::Directory ?
                            ErrorCode::FileSystemIsDirectory :
                            ErrorCode::FileSystemNotDirectory
                        );
                    }
                }
                else if (existing.GetError().Code() != ErrorCode::FileSystemNotFound)
                {
                    return existing.GetError();
                }

                // Native FILE_RENAME_INFORMATION layout; target is one leaf
                // relative to a retained target directory handle.
                struct RenameRecord
                {
                    ULONG  flags;
                    HANDLE root;
                    ULONG  length;
                    WCHAR  name[1];
                };
                RenameRecord record{};

                record.flags = 3;
                record.root = b.Get();
                record.length = static_cast<ULONG>(b.name.size() * sizeof(wchar_t));

                const auto                header = offsetof(RenameRecord, name);
                std::vector<std::uint8_t> bytes((std::max)(sizeof(RenameRecord), header + record.length), 0);

                std::memcpy(bytes.data(), &record, header);
                std::memcpy(bytes.data() + header, b.name.data(), record.length);

                return SetNt(child.Value().Get(), RenameEx, bytes.data(), static_cast<ULONG>(bytes.size()));
            }

        private:
            std::shared_ptr<Owner> m_owner;
            std::shared_ptr<Node>  m_root;
            NativeFileSystemLimits m_limits;

            Result<FileSystemStat> CheckedInfo(HANDLE handle)
            {
                auto info = Info(handle);
                if (!info)
                {
                    return info.GetError();
                }

                if (info.Value().device != m_owner->device)
                {
                    return NativeFsError(ErrorCode::FileSystemCrossMount);
                }

                return info;
            }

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

                auto info = CheckedInfo(node->handle.Get());
                if (!info)
                {
                    return info.GetError();
                }

                if (requireDirectory && info.Value().links == 0)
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
        if (!Api().create || !Api().set || !Api().error)
        {
            return NativeFsError(ErrorCode::FileSystemNotSupported);
        }

        if (directory.native().find(L'\0') != std::wstring::npos)
        {
            return NativeFsError(ErrorCode::FileSystemInvalidConfiguration);
        }

        std::lock_guard lock(NativeFileSystemMutex());

        // Root is a trusted Host path. No final reparse point; exclude delete
        // sharing on the configured root itself for its entire lifetime.
        Handle root(::CreateFileW(
            directory.c_str(),
            DirectoryAccess,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr
        ));
        if (!root)
        {
            return OsError();
        }

        auto info = Info(root.Get());
        if (!info)
        {
            return info.GetError();
        }

        if (info.Value().kind != FileSystemNodeKind::Directory)
        {
            return NativeFsError(ErrorCode::FileSystemNotDirectory);
        }

        return std::shared_ptr<IFileSystemProvider>(
            std::make_shared<WindowsBackend>(std::move(root), info.Value().device, limits)
        );
    }
}

#endif
