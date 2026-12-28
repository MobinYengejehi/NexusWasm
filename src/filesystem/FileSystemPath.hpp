#pragma once

#include <nexuswasm/FileSystemService.hpp>

namespace nexus::detail
{
    inline constexpr std::size_t MaxFsPath = 4096;
    inline constexpr std::size_t MaxFsTransfer = 1024 * 1024;
    inline constexpr std::size_t MaxFsComponents = 128;

    // Conservative portable path grammar: no absolute or drive-relative
    // names, backslashes, embedded NUL, colon, or parent traversal.
    inline Result<std::string> NormalizeFileSystemPath(std::string_view input)
    {
        const auto invalid = Error{
            ErrorCode::FileSystemInvalidPath,
            "Unsafe or invalid VFS path"
        };

        if (
            input.empty() || input.size() > MaxFsPath || input.front() == '/' ||
            input.find_first_of("\\:") != std::string_view::npos ||
            input.find('\0') != std::string_view::npos
        )
        {
            return invalid;
        }

        std::string path;
        std::size_t count = 0;
        while (!input.empty())
        {
            const auto slash = input.find('/');
            const auto component = input.substr(0, slash);
            if (component == ".." || component.size() > 255)
            {
                return invalid;
            }

            if (!component.empty() && component != ".")
            {
                if (++count > MaxFsComponents)
                {
                    return invalid;
                }
                if (!path.empty())
                {
                    path += '/';
                }

                path.append(component.data(), component.size());
            }

            if (slash == std::string_view::npos)
            {
                break;
            }

            input.remove_prefix(slash + 1);
        }

        // Preserve directory requirement for trailing slash at the frontend.
        return path.empty() ? std::string{ "." } : std::move(path);
    }

    inline bool HasFinalDot(std::string_view path)
    {
        while (!path.empty() && path.back() == '/')
        {
            path.remove_suffix(1);
        }

        return path == "." || (path.size() >= 2 && path.substr(path.size() - 2) == "/.");
    }

    inline bool ValidMountPath(std::string_view path)
    {
        if (path == "/")
        {
            return true;
        }
        if (path.size() < 2 || path.size() > MaxFsPath || path.front() != '/' || path.back() == '/')
        {
            return false;
        }

        auto normalized = NormalizeFileSystemPath(path.substr(1));

        return normalized && normalized.Value() != "." && normalized.Value() == path.substr(1);
    }
}
