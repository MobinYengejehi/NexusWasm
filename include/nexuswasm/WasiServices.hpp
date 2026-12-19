#pragma once

#ifndef NEXUSWASM_WASI_SERVICES_HEADER
#define NEXUSWASM_WASI_SERVICES_HEADER

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nexuswasm/Export.hpp>
#include <nexuswasm/OutputService.hpp>
#include <nexuswasm/Service.hpp>

namespace nexus
{
    // The provider returns up to maxByteCount bytes. An empty payload means
    // end-of-file. Providers that represent an interactive terminal may block
    // until bytes are available or the input stream is closed.
    using StandardInputProvider = std::function<Result<ServicePayload>(const RequestContext&, std::uint32_t maxByteCount)>;

    class NEXUSWASM_API StandardInputService final
    {
    public:
        [[nodiscard]]
        static ServiceId Id();

        [[nodiscard]]
        static constexpr std::uint32_t Version() noexcept
        {
            return 1;
        }

        [[nodiscard]]
        static FrontendId WasiPreview1Frontend();

        [[nodiscard]]
        static Result<void> Register(const ServiceScope& runtime);

        [[nodiscard]]
        static Result<void> DefineProvider(const ServiceScope& scope, StandardInputProvider provider);

        [[nodiscard]]
        static Result<ProviderInstallStatus> DefineDefaultProvider(const ServiceScope& scope, StandardInputProvider provider);

        [[nodiscard]]
        static Result<ServicePayload> Read(
            const ServiceScope& scope,
            const FrontendId&   frontend,
            std::uint32_t       maxByteCount
        );
    };

    enum class WasiClockId : std::uint32_t
    {
        Realtime = 0,
        Monotonic = 1,
        ProcessCpuTime = 2,
        ThreadCpuTime = 3
    };

    struct WasiClockRequest final
    {
        WasiClockId   clock = WasiClockId::Realtime;
        std::uint64_t precisionNanoseconds = 0;
        bool          resolution = false;
    };

    using WasiClockProvider = std::function<Result<std::uint64_t>(const RequestContext&, const WasiClockRequest&)>;

    class NEXUSWASM_API ClockService final
    {
    public:
        [[nodiscard]]
        static ServiceId Id();

        [[nodiscard]]
        static constexpr std::uint32_t Version() noexcept
        {
            return 1;
        }

        [[nodiscard]]
        static FrontendId WasiPreview1Frontend();

        [[nodiscard]]
        static Result<void> Register(const ServiceScope& runtime);

        [[nodiscard]]
        static Result<void> DefineProvider(const ServiceScope& scope, WasiClockProvider provider);

        [[nodiscard]]
        static Result<ProviderInstallStatus> DefineDefaultProvider(const ServiceScope& scope, WasiClockProvider provider);

        [[nodiscard]]
        static Result<std::uint64_t> GetTime(
            const ServiceScope& scope,
            const FrontendId&   frontend,
            WasiClockId         clock,
            std::uint64_t       precisionNanoseconds
        );

        [[nodiscard]]
        static Result<std::uint64_t> GetResolution(
            const ServiceScope& scope,
            const FrontendId&   frontend,
            WasiClockId         clock
        );
    };

    using WasiRandomProvider = std::function<Result<ServicePayload>(const RequestContext&, std::uint32_t byteCount)>;

    class NEXUSWASM_API RandomService final
    {
    public:
        [[nodiscard]]
        static ServiceId Id();

        [[nodiscard]]
        static constexpr std::uint32_t Version() noexcept
        {
            return 1;
        }

        [[nodiscard]]
        static FrontendId WasiPreview1Frontend();

        [[nodiscard]]
        static Result<void> Register(const ServiceScope& runtime);

        [[nodiscard]]
        static Result<void> DefineProvider(const ServiceScope& scope, WasiRandomProvider provider);

        [[nodiscard]]
        static Result<ProviderInstallStatus> DefineDefaultProvider(const ServiceScope& scope, WasiRandomProvider provider);

        [[nodiscard]]
        static Result<ServicePayload> GetBytes(
            const ServiceScope& scope,
            const FrontendId&   frontend,
            std::uint32_t       byteCount
        );
    };

    using WasiArgumentsProvider = std::function<Result<std::vector<std::string>>(const RequestContext&)>;

    class NEXUSWASM_API ArgumentsService final
    {
    public:
        [[nodiscard]]
        static ServiceId Id();

        [[nodiscard]]
        static constexpr std::uint32_t Version() noexcept
        {
            return 1;
        }

        [[nodiscard]]
        static FrontendId WasiPreview1Frontend();

        [[nodiscard]]
        static Result<void> Register(const ServiceScope& runtime);

        [[nodiscard]]
        static Result<void> DefineProvider(const ServiceScope& scope, WasiArgumentsProvider provider);

        [[nodiscard]]
        static Result<ProviderInstallStatus> DefineDefaultProvider(const ServiceScope& scope, WasiArgumentsProvider provider);

        [[nodiscard]]
        static Result<std::vector<std::string>> Get(
            const ServiceScope& scope,
            const FrontendId&   frontend,
            std::string_view    operation = "args_get"
        );
    };

    using WasiEnvironment = std::vector<std::pair<std::string, std::string>>;
    using WasiEnvironmentProvider = std::function<Result<WasiEnvironment>(const RequestContext&)>;

    class NEXUSWASM_API EnvironmentService final
    {
    public:
        [[nodiscard]]
        static ServiceId Id();

        [[nodiscard]]
        static constexpr std::uint32_t Version() noexcept
        {
            return 1;
        }

        [[nodiscard]]
        static FrontendId WasiPreview1Frontend();

        [[nodiscard]]
        static Result<void> Register(const ServiceScope& runtime);

        [[nodiscard]]
        static Result<void> DefineProvider(const ServiceScope& scope, WasiEnvironmentProvider provider);

        [[nodiscard]]
        static Result<ProviderInstallStatus> DefineDefaultProvider(const ServiceScope& scope, WasiEnvironmentProvider provider);

        [[nodiscard]]
        static Result<WasiEnvironment> Get(
            const ServiceScope& scope,
            const FrontendId&   frontend,
            std::string_view    operation = "environ_get"
        );
    };

    // Registers the complete Phase 10 WASI Preview 1 service surface at a
    // Runtime scope. Registration does not grant capabilities or install
    // providers; the host must do both explicitly.
    [[nodiscard]]
    NEXUSWASM_API Result<void> RegisterWasiServices(const ServiceScope& runtime);
}

#endif
