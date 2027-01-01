#pragma once

#ifndef NEXUSWASM_DEFAULT_PROVIDERS_HEADER
#define NEXUSWASM_DEFAULT_PROVIDERS_HEADER

#include <cstddef>
#include <iosfwd>
#include <string>
#include <vector>

#include <nexuswasm/Export.hpp>
#include <nexuswasm/WasiServices.hpp>
#include <nexuswasm/FileSystemService.hpp>

namespace nexus
{
    struct DefaultProviderOptions final
    {
        bool installStandardInput = true;
        bool installOutput = true;
        bool installArguments = true;
        bool installEnvironment = true;
        bool installClock = true;
        bool installRandom = true;

        // Non-owning stream overrides. A null pointer selects the matching
        // process standard stream. Supplied streams must outlive the Runtime
        // providers that capture them.
        std::istream* standardInput = nullptr;
        std::ostream* standardOutput = nullptr;
        std::ostream* standardError = nullptr;

        // Deliberately explicit: the helper never inherits the host process
        // environment or command line implicitly.
        std::vector<std::string> arguments;
        WasiEnvironment          environment;

        // Root-only bounded memory VFS; no capability is granted implicitly.
        bool                   installFileSystem = true;
        MemoryFileSystemLimits fileSystemLimits{};
    };

    struct DefaultProviderEntry final
    {
        ServiceId             service;
        ProviderInstallStatus status;
    };

    struct DefaultProviderReport final
    {
        std::vector<DefaultProviderEntry> entries;

        [[nodiscard]]
        std::size_t InstalledCount() const noexcept
        {
            std::size_t count = 0;
            for (const auto& entry : entries)
            {
                if (entry.status == ProviderInstallStatus::Installed)
                {
                    ++count;
                }
            }

            return count;
        }

        [[nodiscard]]
        std::size_t PreservedExistingCount() const noexcept
        {
            std::size_t count = 0;
            for (const auto& entry : entries)
            {
                if (entry.status == ProviderInstallStatus::PreservedExisting)
                {
                    ++count;
                }
            }

            return count;
        }
    };

    // Installs standard-library-backed providers at the Runtime scope only.
    // RegisterWasiServices(runtime) must be called first for standard services.
    // The filesystem default registers its own v1 service. Existing Runtime
    // providers are preserved, and no capability is granted by this helper.
    [[nodiscard]]
    NEXUSWASM_API Result<DefaultProviderReport> DefineDefaultProviders(
        const ServiceScope&    runtime,
        DefaultProviderOptions options = {}
    );
}

#endif
