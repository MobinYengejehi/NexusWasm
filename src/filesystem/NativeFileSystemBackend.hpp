#pragma once

#include <nexuswasm/NativeFileSystem.hpp>

#include <mutex>

#include "filesystem/FileSystemPath.hpp"

namespace nexus::detail
{
    // Serializes Nexus native operations even across separate providers that
    // refer to the same disk tree. No Guest callback or ACL hook runs here.
    std::mutex& NativeFileSystemMutex();

    Result<std::shared_ptr<IFileSystemProvider>> OpenNativeFileSystemBackend(
        const std::filesystem::path& directory,
        NativeFileSystemLimits       limits
    );

    inline Error NativeFsError(ErrorCode code, const char* message = "Native filesystem operation failed.")
    {
        return Error{ code, message };
    }

    inline Result<std::string> NativeRelativePath(std::string_view path, bool mutation = false)
    {
        auto normalized = NormalizeFileSystemPath(path);
        if (!normalized)
        {
            return normalized.GetError();
        }

        if (mutation && (normalized.Value() == "." || HasFinalDot(path)))
        {
            return NativeFsError(ErrorCode::FileSystemInvalidPath);
        }

        return normalized;
    }

    inline bool NativeDirectoryRequired(std::string_view path)
    {
        return !path.empty() && (path.back() == '/' || HasFinalDot(path));
    }
}
