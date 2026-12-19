#include <nexuswasm/WasiServices.hpp>

#include <limits>
#include <utility>

namespace nexus
{
    namespace
    {
        constexpr std::size_t   MaxCollectionBytes = 1024 * 1024;
        constexpr std::uint32_t MaxCollectionEntries = 4096;

        void AppendU32(ServicePayload& bytes, const std::uint32_t value)
        {
            for (std::size_t i = 0; i < 4; ++i)
            {
                bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
            }
        }

        void AppendU64(ServicePayload& bytes, const std::uint64_t value)
        {
            for (std::size_t i = 0; i < 8; ++i)
            {
                bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
            }
        }

        bool ReadU32(const ServicePayload& bytes, std::size_t& offset, std::uint32_t& value)
        {
            if (offset > bytes.size() || bytes.size() - offset < 4)
            {
                return false;
            }

            value = 0;
            for (std::size_t i = 0; i < 4; ++i)
            {
                value |= static_cast<std::uint32_t>(bytes[offset + i]) << (i * 8);
            }

            offset += 4;

            return true;
        }

        bool ReadU64(const ServicePayload& bytes, std::size_t& offset, std::uint64_t& value)
        {
            if (offset > bytes.size() || bytes.size() - offset < 8)
            {
                return false;
            }

            value = 0;
            for (std::size_t i = 0; i < 8; ++i)
            {
                value |= static_cast<std::uint64_t>(bytes[offset + i]) << (i * 8);
            }

            offset += 8;

            return true;
        }

        Result<void> ValidateString(const std::string& value)
        {
            if (value.find('\0') != std::string::npos)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI strings cannot contain embedded NUL bytes."
                };
            }

            return {};
        }

        Result<ServicePayload> EncodeStrings(const std::vector<std::string>& values)
        {
            if (values.size() > MaxCollectionEntries)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI string collection has too many entries."
                };
            }

            ServicePayload bytes;
            bytes.reserve(4);
            AppendU32(bytes, static_cast<std::uint32_t>(values.size()));

            for (const auto& value : values)
            {
                auto valid = ValidateString(value);
                if (!valid)
                {
                    return valid.GetError();
                }

                if (
                    value.size() > (std::numeric_limits<std::uint32_t>::max)() ||
                    bytes.size() > MaxCollectionBytes - 4 ||
                    value.size() > MaxCollectionBytes - bytes.size() - 4
                )
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "WASI string collection exceeds its size limit."
                    };
                }

                AppendU32(bytes, static_cast<std::uint32_t>(value.size()));
                bytes.insert(bytes.end(), value.begin(), value.end());
            }

            if (bytes.size() > MaxCollectionBytes)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI string collection exceeds its size limit."
                };
            }

            return bytes;
        }

        Result<std::vector<std::string>> DecodeStrings(const ServicePayload& bytes)
        {
            if (bytes.size() > MaxCollectionBytes)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI string collection exceeds its size limit."
                };
            }

            std::size_t   offset = 0;
            std::uint32_t count = 0;
            if (!ReadU32(bytes, offset, count) || count > MaxCollectionEntries)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "Malformed WASI string collection header."
                };
            }

            std::vector<std::string> values;
            values.reserve(count);

            for (std::uint32_t i = 0; i < count; ++i)
            {
                std::uint32_t length = 0;
                if (!ReadU32(bytes, offset, length) || offset > bytes.size() || length > bytes.size() - offset)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed WASI string collection entry."
                    };
                }

                values.emplace_back(
                    bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                    bytes.begin() + static_cast<std::ptrdiff_t>(offset + length)
                );

                if (values.back().find('\0') != std::string::npos)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "WASI strings cannot contain embedded NUL bytes."
                    };
                }

                offset += length;
            }

            if (offset != bytes.size())
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI string collection has trailing bytes."
                };
            }

            return values;
        }

        Result<ServicePayload> EncodeEnvironment(const WasiEnvironment& values)
        {
            if (values.size() > MaxCollectionEntries)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI environment has too many entries."
                };
            }

            ServicePayload bytes;
            AppendU32(bytes, static_cast<std::uint32_t>(values.size()));

            for (const auto& entry : values)
            {
                if (
                    entry.first.empty() ||
                    entry.first.find('=') != std::string::npos ||
                    entry.first.find('\0') != std::string::npos ||
                    entry.second.find('\0') != std::string::npos
                )
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "WASI environment contains an invalid name or value."
                    };
                }

                if (
                    entry.first.size() > (std::numeric_limits<std::uint32_t>::max)() ||
                    entry.second.size() > (std::numeric_limits<std::uint32_t>::max)() ||
                    bytes.size() > MaxCollectionBytes - 8 ||
                    entry.first.size() > MaxCollectionBytes - bytes.size() - 8 ||
                    entry.second.size() > MaxCollectionBytes - bytes.size() - 8 - entry.first.size()
                )
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "WASI environment exceeds its size limit."
                    };
                }

                AppendU32(bytes, static_cast<std::uint32_t>(entry.first.size()));
                bytes.insert(bytes.end(), entry.first.begin(), entry.first.end());

                AppendU32(bytes, static_cast<std::uint32_t>(entry.second.size()));
                bytes.insert(bytes.end(), entry.second.begin(), entry.second.end());
            }

            return bytes;
        }

        Result<WasiEnvironment> DecodeEnvironment(const ServicePayload& bytes)
        {
            if (bytes.size() > MaxCollectionBytes)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI environment exceeds its size limit."
                };
            }

            std::size_t   offset = 0;
            std::uint32_t count = 0;
            if (!ReadU32(bytes, offset, count) || count > MaxCollectionEntries)
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "Malformed WASI environment header."
                };
            }

            WasiEnvironment values;
            values.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                std::uint32_t keyLength = 0;
                std::uint32_t valueLength = 0;
                if (!ReadU32(bytes, offset, keyLength) || offset > bytes.size() || keyLength > bytes.size() - offset)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed WASI environment name."
                    };
                }

                std::string key(
                    bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                    bytes.begin() + static_cast<std::ptrdiff_t>(offset + keyLength)
                );

                offset += keyLength;

                if (!ReadU32(bytes, offset, valueLength) || offset > bytes.size() || valueLength > bytes.size() - offset)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed WASI environment value."
                    };
                }

                std::string value(
                    bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                    bytes.begin() + static_cast<std::ptrdiff_t>(offset + valueLength)
                );

                offset += valueLength;

                if (
                    key.empty() ||
                    key.find('=') != std::string::npos ||
                    key.find('\0') != std::string::npos ||
                    value.find('\0') != std::string::npos
                )
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "WASI environment contains an invalid name or value."
                    };
                }

                values.emplace_back(std::move(key), std::move(value));
            }

            if (offset != bytes.size())
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "WASI environment has trailing bytes."
                };
            }

            return values;
        }

        Result<void> Register(
            const ServiceScope&      scope,
            const ServiceId&         id,
            const std::uint32_t      version,
            std::vector<std::string> operations
        )
        {
            auto service = scope.RegisterService(ServiceDefinition{ id, version, std::move(operations) });
            if (!service)
            {
                return service.GetError();
            }

            return scope.RegisterFrontend(id, FrontendId{ "wasi_snapshot_preview1", 1 });
        }

        Result<ServicePayload> Dispatch(
            const ServiceScope& scope,
            const ServiceId&    id,
            const std::uint32_t version,
            const FrontendId&   frontend,
            std::string         operation,
            ServicePayload      payload
        )
        {
            return scope.Dispatch(ServiceRequest{
                id,
                version,
                frontend,
                std::move(operation),
                std::move(payload)
            });
        }
    }

    ServiceId StandardInputService::Id()
    {
        return ServiceId{ "nexus.standard_input" };
    }

    FrontendId StandardInputService::WasiPreview1Frontend()
    {
        return FrontendId{ "wasi_snapshot_preview1", 1 };
    }

    Result<void> StandardInputService::Register(const ServiceScope& runtime)
    {
        return ::nexus::Register(runtime, Id(), Version(), { "stdin" });
    }

    Result<void> StandardInputService::DefineProvider(const ServiceScope& scope, StandardInputProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Standard input provider cannot be empty."
            };
        }

        return scope.DefineProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                std::size_t   offset = 0;
                std::uint32_t maxByteCount = 0;
                if (!ReadU32(payload, offset, maxByteCount) || offset != payload.size() || maxByteCount > MaxCollectionBytes)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed standard input request."
                    };
                }

                auto bytes = provider(context, maxByteCount);
                if (!bytes)
                {
                    return bytes.GetError();
                }

                if (bytes.Value().size() > maxByteCount)
                {
                    return Error{
                        ErrorCode::ServiceProviderFailed,
                        "Standard input provider returned more bytes than requested."
                    };
                }

                return std::move(bytes).Value();
            }
        );
    }

    Result<ProviderInstallStatus> StandardInputService::DefineDefaultProvider(const ServiceScope& scope, StandardInputProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Standard input provider cannot be empty."
            };
        }

        return scope.DefineDefaultProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                std::size_t   offset = 0;
                std::uint32_t maxByteCount = 0;
                if (!ReadU32(payload, offset, maxByteCount) || offset != payload.size() || maxByteCount > MaxCollectionBytes)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed standard input request."
                    };
                }

                auto bytes = provider(context, maxByteCount);
                if (!bytes)
                {
                    return bytes.GetError();
                }

                if (bytes.Value().size() > maxByteCount)
                {
                    return Error{
                        ErrorCode::ServiceProviderFailed,
                        "Standard input provider returned more bytes than requested."
                    };
                }

                return std::move(bytes).Value();
            }
        );
    }

    Result<ServicePayload> StandardInputService::Read(
        const ServiceScope& scope,
        const FrontendId&   frontend,
        const std::uint32_t maxByteCount
    )
    {
        if (maxByteCount > MaxCollectionBytes)
        {
            return Error{
                ErrorCode::InvalidServiceRequest,
                "Standard input request exceeds the transfer limit."
            };
        }

        if (maxByteCount == 0)
        {
            return ServicePayload{};
        }

        ServicePayload request;
        AppendU32(request, maxByteCount);

        auto response = Dispatch(scope, Id(), Version(), frontend, "stdin", std::move(request));
        if (!response)
        {
            return response.GetError();
        }

        if (response.Value().size() > maxByteCount)
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Standard input provider returned more bytes than requested."
            };
        }

        return std::move(response).Value();
    }

    ServiceId ClockService::Id()
    {
        return ServiceId{ "nexus.clock" };
    }

    FrontendId ClockService::WasiPreview1Frontend()
    {
        return FrontendId{ "wasi_snapshot_preview1", 1 };
    }

    Result<void> ClockService::Register(const ServiceScope& runtime)
    {
        return ::nexus::Register(runtime, Id(), Version(), { "clock_time_get", "clock_res_get" });
    }

    Result<void> ClockService::DefineProvider(const ServiceScope& scope, WasiClockProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Clock provider cannot be empty."
            };
        }

        return scope.DefineProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                std::size_t   offset = 0;
                std::uint32_t clock = 0;
                std::uint64_t precision = 0;
                if (!ReadU32(payload, offset, clock) || !ReadU64(payload, offset, precision) || offset >= payload.size() || payload.size() != offset + 1)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed clock request."
                    };
                }

                WasiClockRequest request{ static_cast<WasiClockId>(clock), precision, payload[offset] != 0 };
                if (payload[offset] > 1 || request.resolution != (context.operation == "clock_res_get"))
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Clock request does not match its service operation."
                    };
                }

                auto value = provider(context, request);
                if (!value)
                {
                    return value.GetError();
                }

                ServicePayload response;
                AppendU64(response, value.Value());
                return response;
            }
        );
    }

    Result<ProviderInstallStatus> ClockService::DefineDefaultProvider(const ServiceScope& scope, WasiClockProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Clock provider cannot be empty."
            };
        }

        return scope.DefineDefaultProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                std::size_t   offset = 0;
                std::uint32_t clock = 0;
                std::uint64_t precision = 0;
                if (!ReadU32(payload, offset, clock) || !ReadU64(payload, offset, precision) || offset >= payload.size() || payload.size() != offset + 1)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed clock request."
                    };
                }

                WasiClockRequest request{ static_cast<WasiClockId>(clock), precision, payload[offset] != 0 };
                if (payload[offset] > 1 || request.resolution != (context.operation == "clock_res_get"))
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Clock request does not match its service operation."
                    };
                }

                auto value = provider(context, request);
                if (!value)
                {
                    return value.GetError();
                }

                ServicePayload response;
                AppendU64(response, value.Value());

                return response;
            }
        );
    }

    Result<std::uint64_t> ClockService::GetTime(
        const ServiceScope& scope,
        const FrontendId&   frontend,
        const WasiClockId   clock,
        const std::uint64_t precisionNanoseconds
    )
    {
        ServicePayload request;
        AppendU32(request, static_cast<std::uint32_t>(clock));
        AppendU64(request, precisionNanoseconds);
        request.push_back(0);

        auto response = Dispatch(scope, Id(), Version(), frontend, "clock_time_get", std::move(request));
        if (!response)
        {
            return response.GetError();
        }

        std::size_t   offset = 0;
        std::uint64_t value = 0;
        if (!ReadU64(response.Value(), offset, value) || offset != response.Value().size())
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Clock provider returned a malformed timestamp."
            };
        }

        return value;
    }

    Result<std::uint64_t> ClockService::GetResolution(
        const ServiceScope& scope,
        const FrontendId&   frontend,
        const WasiClockId   clock
    )
    {
        ServicePayload request;
        AppendU32(request, static_cast<std::uint32_t>(clock));
        AppendU64(request, 0);
        request.push_back(1);

        auto response = Dispatch(scope, Id(), Version(), frontend, "clock_res_get", std::move(request));
        if (!response)
        {
            return response.GetError();
        }

        std::size_t   offset = 0;
        std::uint64_t value = 0;
        if (!ReadU64(response.Value(), offset, value) || offset != response.Value().size())
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Clock provider returned a malformed resolution."
            };
        }

        return value;
    }

    ServiceId RandomService::Id()
    {
        return ServiceId{ "nexus.random" };
    }

    FrontendId RandomService::WasiPreview1Frontend()
    {
        return FrontendId{ "wasi_snapshot_preview1", 1 };
    }

    Result<void> RandomService::Register(const ServiceScope& runtime)
    {
        return ::nexus::Register(runtime, Id(), Version(), { "random_get" });
    }

    Result<void> RandomService::DefineProvider(const ServiceScope& scope, WasiRandomProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Random provider cannot be empty."
            };
        }

        return scope.DefineProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                std::size_t   offset = 0;
                std::uint32_t count = 0;
                if (!ReadU32(payload, offset, count) || offset != payload.size() || count > MaxCollectionBytes)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed random request."
                    };
                }

                return provider(context, count);
            }
        );
    }

    Result<ProviderInstallStatus> RandomService::DefineDefaultProvider(const ServiceScope& scope, WasiRandomProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Random provider cannot be empty."
            };
        }

        return scope.DefineDefaultProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                std::size_t   offset = 0;
                std::uint32_t count = 0;
                if (!ReadU32(payload, offset, count) || offset != payload.size() || count > MaxCollectionBytes)
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Malformed random request."
                    };
                }

                return provider(context, count);
            }
        );
    }

    Result<ServicePayload> RandomService::GetBytes(
        const ServiceScope& scope,
        const FrontendId&   frontend,
        const std::uint32_t byteCount
    )
    {
        if (byteCount > MaxCollectionBytes)
        {
            return Error{
                ErrorCode::InvalidServiceRequest,
                "Random request exceeds the WASI transfer limit."
            };
        }

        ServicePayload request;
        AppendU32(request, byteCount);

        auto response = Dispatch(scope, Id(), Version(), frontend, "random_get", std::move(request));
        if (!response)
        {
            return response.GetError();
        }

        if (response.Value().size() != byteCount)
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Random provider returned an incorrect byte count."
            };
        }

        return std::move(response).Value();
    }

    ServiceId ArgumentsService::Id()
    {
        return ServiceId{ "nexus.arguments" };
    }

    FrontendId ArgumentsService::WasiPreview1Frontend()
    {
        return FrontendId{ "wasi_snapshot_preview1", 1 };
    }

    Result<void> ArgumentsService::Register(const ServiceScope& runtime)
    {
        return ::nexus::Register(runtime, Id(), Version(), { "args_sizes_get", "args_get" });
    }

    Result<void> ArgumentsService::DefineProvider(const ServiceScope& scope, WasiArgumentsProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Arguments provider cannot be empty."
            };
        }

        return scope.DefineProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                if (!payload.empty())
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Arguments request must be empty."
                    };
                }

                auto values = provider(context);
                if (!values)
                {
                    return values.GetError();
                }

                return EncodeStrings(values.Value());
            }
        );
    }

    Result<ProviderInstallStatus> ArgumentsService::DefineDefaultProvider(const ServiceScope& scope, WasiArgumentsProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Arguments provider cannot be empty."
            };
        }

        return scope.DefineDefaultProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                if (!payload.empty())
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Arguments request must be empty."
                    };
                }

                auto values = provider(context);
                if (!values)
                {
                    return values.GetError();
                }

                return EncodeStrings(values.Value());
            }
        );
    }

    Result<std::vector<std::string>> ArgumentsService::Get(
        const ServiceScope&    scope,
        const FrontendId&      frontend,
        const std::string_view operation
    )
    {
        if (operation != "args_get" && operation != "args_sizes_get")
        {
            return Error{
                ErrorCode::InvalidServiceRequest,
                "Unknown arguments operation."
            };
        }

        auto response = Dispatch(scope, Id(), Version(), frontend, std::string{ operation }, {});
        if (!response)
        {
            return response.GetError();
        }

        return DecodeStrings(response.Value());
    }

    ServiceId EnvironmentService::Id()
    {
        return ServiceId{ "nexus.environment" };
    }

    FrontendId EnvironmentService::WasiPreview1Frontend()
    {
        return FrontendId{ "wasi_snapshot_preview1", 1 };
    }

    Result<void> EnvironmentService::Register(const ServiceScope& runtime)
    {
        return ::nexus::Register(runtime, Id(), Version(), { "environ_sizes_get", "environ_get" });
    }

    Result<void> EnvironmentService::DefineProvider(const ServiceScope& scope, WasiEnvironmentProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Environment provider cannot be empty."
            };
        }

        return scope.DefineProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                if (!payload.empty())
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Environment request must be empty."
                    };
                }

                auto values = provider(context);
                if (!values)
                {
                    return values.GetError();
                }

                return EncodeEnvironment(values.Value());
            }
        );
    }

    Result<ProviderInstallStatus> EnvironmentService::DefineDefaultProvider(const ServiceScope& scope, WasiEnvironmentProvider provider)
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Environment provider cannot be empty."
            };
        }

        return scope.DefineDefaultProvider(
            Id(),
            Version(),
            [provider = std::move(provider)](const RequestContext& context, const ServicePayload& payload) -> Result<ServicePayload>
            {
                if (!payload.empty())
                {
                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Environment request must be empty."
                    };
                }

                auto values = provider(context);
                if (!values)
                {
                    return values.GetError();
                }

                return EncodeEnvironment(values.Value());
            }
        );
    }

    Result<WasiEnvironment> EnvironmentService::Get(
        const ServiceScope&    scope,
        const FrontendId&      frontend,
        const std::string_view operation
    )
    {
        if (operation != "environ_get" && operation != "environ_sizes_get")
        {
            return Error{
                ErrorCode::InvalidServiceRequest,
                "Unknown environment operation."
            };
        }

        auto response = Dispatch(scope, Id(), Version(), frontend, std::string{ operation }, {});
        if (!response)
        {
            return response.GetError();
        }

        return DecodeEnvironment(response.Value());
    }

    Result<void> RegisterWasiServices(const ServiceScope& runtime)
    {
        auto input = StandardInputService::Register(runtime);
        if (!input)
        {
            return input.GetError();
        }

        auto output = OutputService::Register(runtime);
        if (!output)
        {
            return output.GetError();
        }

        auto arguments = ArgumentsService::Register(runtime);
        if (!arguments)
        {
            return arguments.GetError();
        }

        auto environment = EnvironmentService::Register(runtime);
        if (!environment)
        {
            return environment.GetError();
        }

        auto clock = ClockService::Register(runtime);
        if (!clock)
        {
            return clock.GetError();
        }

        return RandomService::Register(runtime);
    }
}
