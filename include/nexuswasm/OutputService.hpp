#pragma once

#ifndef NEXUSWASM_OUTPUT_SERVICE_HEADER
#define NEXUSWASM_OUTPUT_SERVICE_HEADER

#include <functional>

#include <nexuswasm/Export.hpp>
#include <nexuswasm/Service.hpp>

namespace nexus
{
    enum class OutputStream: std::uint8_t
    {
        Stdout,
        Stderr
    };

    using OutputProvider = std::function<Result<void>(const RequestContext&, OutputStream, const ServicePayload&)>;

    class NEXUSWASM_API OutputService final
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
        static Result<void> DefineProvider(
            const ServiceScope& scope,
            OutputProvider      provider
        );

        [[nodiscard]]
        static Result<ProviderInstallStatus> DefineDefaultProvider(
            const ServiceScope& scope,
            OutputProvider      provider
        );

        [[nodiscard]]
        static Result<void> Write(
            const ServiceScope& scope,
            const FrontendId&   frontend,
            OutputStream        stream,
            ServicePayload      bytes
        );
    };
}

#endif
