#include <nexuswasm/OutputService.hpp>

#include <utility>

namespace nexus
{
    ServiceId OutputService::Id()
    {
        return ServiceId{ "nexus.output" };
    }

    FrontendId OutputService::WasiPreview1Frontend()
    {
        return FrontendId{ "wasi_snapshot_preview1", 1 };
    }

    Result<void> OutputService::Register(const ServiceScope& runtime)
    {
        auto result = runtime.RegisterService(ServiceDefinition{ Id(), Version(), { "stdout", "stderr" } });
        if (!result)
        {
            return result.GetError();
        }

        return runtime.RegisterFrontend(Id(), WasiPreview1Frontend());
    }

    Result<void> OutputService::DefineProvider(
        const ServiceScope& scope,
        OutputProvider      provider
    )
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Output provider cannot be empty."
            };
        }

        return scope.DefineProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](
                const RequestContext& context,
                const ServicePayload& bytes
            ) -> Result<ServicePayload>
            {
                OutputStream stream;
                if (context.operation == "stdout")
                {
                    stream = OutputStream::Stdout;
                }
                else if (context.operation == "stderr")
                {
                    stream = OutputStream::Stderr;
                }
                else
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Unknown output stream."
                    };
                }

                auto result = provider(context, stream, bytes);
                if (!result)
                {
                    return result.GetError();
                }

                return ServicePayload{};
            }
        );
    }

    Result<ProviderInstallStatus> OutputService::DefineDefaultProvider(
        const ServiceScope& scope,
        OutputProvider      provider
    )
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Output provider cannot be empty."
            };
        }

        return scope.DefineDefaultProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](
                const RequestContext& context,
                const ServicePayload& bytes
            ) -> Result<ServicePayload>
            {
                OutputStream stream;
                if (context.operation == "stdout")
                {
                    stream = OutputStream::Stdout;
                }
                else if (context.operation == "stderr")
                {
                    stream = OutputStream::Stderr;
                }
                else
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Unknown output stream."
                    };
                }

                auto result = provider(context, stream, bytes);
                if (!result)
                {
                    return result.GetError();
                }

                return ServicePayload{};
            }
        );
    }

    Result<void> OutputService::Write(
        const ServiceScope& scope,
        const FrontendId&   frontend,
        const OutputStream  stream,
        ServicePayload      bytes
    )
    {
        if (stream != OutputStream::Stdout && stream != OutputStream::Stderr)
        {
            return Error{
                ErrorCode::InvalidServiceRequest,
                "Unknown output stream."
            };
        }

        auto result = scope.Dispatch(ServiceRequest{
            Id(),
            Version(),
            frontend,
            stream == OutputStream::Stdout ? "stdout" : "stderr",
            std::move(bytes)
        });
        if (!result)
        {
            return result.GetError();
        }

        if (!result.Value().empty())
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Output provider returned an invalid response."
            };
        }

        return {};
    }
}
