#include <nexuswasm/DefaultProviders.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <random>
#include <utility>

namespace nexus
{
    namespace
    {
        std::mutex& ConsoleInputMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        std::mutex& ConsoleOutputMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        template<typename Clock>
        std::uint64_t ClockResolutionNanoseconds() noexcept
        {
            const auto value = std::chrono::duration_cast<std::chrono::nanoseconds>(typename Clock::duration{ 1 }).count();
            return value > 0 ? static_cast<std::uint64_t>(value) : 1;
        }

        template<typename Duration>
        Result<std::uint64_t> ToNanoseconds(const Duration duration)
        {
            const long double value = std::chrono::duration<long double, std::nano>{ duration }.count();
            if (value < 0 || value > static_cast<long double>((std::numeric_limits<std::uint64_t>::max)()))
            {
                return Error{
                    ErrorCode::ServiceProviderFailed,
                    "Clock value cannot be represented as unsigned nanoseconds."
                };
            }

            return static_cast<std::uint64_t>(value);
        }

        Result<std::uint64_t> ProcessCpuNanoseconds()
        {
            const auto ticks = std::clock();
            if (ticks == static_cast<std::clock_t>(-1))
            {
                return Error{
                    ErrorCode::ServiceProviderFailed,
                    "The C runtime does not expose process CPU time."
                };
            }

            const long double value = (
                static_cast<long double>(ticks) * 1000000000.0L /
                static_cast<long double>(CLOCKS_PER_SEC)
            );

            if (value < 0 || value > static_cast<long double>((std::numeric_limits<std::uint64_t>::max)()))
            {
                return Error{
                    ErrorCode::ServiceProviderFailed,
                    "Process CPU time cannot be represented as unsigned nanoseconds."
                };
            }

            return static_cast<std::uint64_t>(value);
        }

        Result<std::uint64_t> ProcessCpuResolutionNanoseconds()
        {
            if (CLOCKS_PER_SEC <= 0)
            {
                return Error{
                    ErrorCode::ServiceProviderFailed,
                    "The C runtime exposes an invalid process CPU clock frequency."
                };
            }

            const long double value = 1000000000.0L / static_cast<long double>(CLOCKS_PER_SEC);

            return static_cast<std::uint64_t>((std::max)(1.0L, value));
        }

        Result<void> Record(
            DefaultProviderReport&        report,
            const ServiceId&              service,
            Result<ProviderInstallStatus> result
        )
        {
            if (!result)
            {
                return result.GetError();
            }

            report.entries.push_back(DefaultProviderEntry{ service, result.Value() });

            return {};
        }
    }

    Result<DefaultProviderReport> DefineDefaultProviders(
        const ServiceScope&    runtime,
        DefaultProviderOptions options
    )
    {
        const auto identity = runtime.Identity();
        if (!identity)
        {
            return identity.GetError();
        }

        if (identity.Value().kind != ServiceScopeKind::Runtime)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Default providers can only be installed at the Runtime scope."
            };
        }

        DefaultProviderReport report;

        if (options.installStandardInput)
        {
            auto* input = options.standardInput != nullptr ? options.standardInput : &std::cin;
            auto  inputMutex = (
                options.standardInput != nullptr ?
                std::make_shared<std::mutex>() :
                std::shared_ptr<std::mutex>{ &ConsoleInputMutex(), [](std::mutex*){} }
            );
            auto  result = StandardInputService::DefineDefaultProvider(
                runtime,
                [input, inputMutex](const RequestContext&, const std::uint32_t maxByteCount) -> Result<ServicePayload>
                {
                    const std::lock_guard<std::mutex> lock{ *inputMutex };

                    ServicePayload bytes;
                    bytes.reserve(maxByteCount);

                    while (bytes.size() < maxByteCount)
                    {
                        const auto character = input->get();
                        if (character == std::char_traits<char>::eof())
                        {
                            if (input->bad() || (input->fail() && !input->eof()))
                            {
                                return Error{
                                    ErrorCode::ServiceProviderFailed,
                                    "Standard input stream failed."
                                };
                            }

                            break;
                        }

                        bytes.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(character)));

                        if (character == '\n')
                        {
                            break;
                        }
                    }

                    return bytes;
                }
            );

            auto recorded = Record(report, StandardInputService::Id(), std::move(result));
            if (!recorded)
            {
                return recorded.GetError();
            }
        }

        if (options.installOutput)
        {
            auto* output = options.standardOutput != nullptr ? options.standardOutput : &std::cout;
            auto* error = options.standardError != nullptr ? options.standardError : &std::cerr;
            auto  outputMutex = std::shared_ptr<std::mutex>{ &ConsoleOutputMutex(), [](std::mutex*){} };
            auto  result = OutputService::DefineDefaultProvider(
                runtime,
                [output, error, outputMutex](const RequestContext&, const OutputStream stream, const ServicePayload& bytes) -> Result<void>
                {
                    const std::lock_guard<std::mutex> lock{ *outputMutex };

                    auto* destination = stream == OutputStream::Stdout ? output : error;
                    if (bytes.size() > static_cast<std::size_t>((std::numeric_limits<std::streamsize>::max)()))
                    {
                        return Error{
                            ErrorCode::ServiceProviderFailed,
                            "Output payload exceeds the host stream size limit."
                        };
                    }

                    if (!bytes.empty())
                    {
                        destination->write(
                            reinterpret_cast<const char*>(bytes.data()),
                            static_cast<std::streamsize>(bytes.size())
                        );
                    }

                    destination->flush();

                    if (!*destination)
                    {
                        return Error{
                            ErrorCode::ServiceProviderFailed,
                            (
                                stream == OutputStream::Stdout
                                ? "Standard output stream failed."
                                : "Standard error stream failed."
                            )
                        };
                    }

                    return {};
                }
            );

            auto recorded = Record(report, OutputService::Id(), std::move(result));
            if (!recorded)
            {
                return recorded.GetError();
            }
        }

        if (options.installArguments)
        {
            auto values = std::make_shared<const std::vector<std::string>>(std::move(options.arguments));
            auto result = ArgumentsService::DefineDefaultProvider(
                runtime,
                [values](const RequestContext&) -> Result<std::vector<std::string>>
                {
                    return *values;
                }
            );

            auto recorded = Record(report, ArgumentsService::Id(), std::move(result));
            if (!recorded)
            {
                return recorded.GetError();
            }
        }

        if (options.installEnvironment)
        {
            auto values = std::make_shared<const WasiEnvironment>(std::move(options.environment));
            auto result = EnvironmentService::DefineDefaultProvider(
                runtime,
                [values](const RequestContext&) -> Result<WasiEnvironment>
                {
                    return *values;
                }
            );

            auto recorded = Record(report, EnvironmentService::Id(), std::move(result));
            if (!recorded)
            {
                return recorded.GetError();
            }
        }

        if (options.installClock)
        {
            auto result = ClockService::DefineDefaultProvider(
                runtime,
                [](const RequestContext&, const WasiClockRequest& request) -> Result<std::uint64_t>
                {
                    switch (request.clock)
                    {
                    case WasiClockId::Realtime:
                        if (request.resolution)
                        {
                            return ClockResolutionNanoseconds<std::chrono::system_clock>();
                        }
                        return ToNanoseconds(std::chrono::system_clock::now().time_since_epoch());
                    case WasiClockId::Monotonic:
                        if (request.resolution)
                        {
                            return ClockResolutionNanoseconds<std::chrono::steady_clock>();
                        }
                        return ToNanoseconds(std::chrono::steady_clock::now().time_since_epoch());
                    case WasiClockId::ProcessCpuTime:
                        return (
                            request.resolution ?
                            ProcessCpuResolutionNanoseconds() :
                            ProcessCpuNanoseconds()
                        );
                    case WasiClockId::ThreadCpuTime:
                        return Error{
                            ErrorCode::InvalidServiceRequest,
                            "The portable C++ default clock provider does not expose thread CPU time."
                        };
                    }

                    return Error{
                        ErrorCode::InvalidServiceRequest,
                        "Unknown WASI clock ID."
                    };
                }
            );

            auto recorded = Record(report, ClockService::Id(), std::move(result));
            if (!recorded)
            {
                return recorded.GetError();
            }
        }

        if (options.installRandom)
        {
            auto result = RandomService::DefineDefaultProvider(
                runtime,
                [](const RequestContext&, const std::uint32_t byteCount) -> Result<ServicePayload>
                {
                    thread_local std::random_device             source;
                    std::uniform_int_distribution<unsigned int> distribution{ 0, 255 };

                    ServicePayload bytes(byteCount);
                    for (auto& byte : bytes)
                    {
                        byte = static_cast<std::uint8_t>(distribution(source));
                    }

                    return bytes;
                }
            );

            auto recorded = Record(report, RandomService::Id(), std::move(result));
            if (!recorded)
            {
                return recorded.GetError();
            }
        }

        if (options.installFileSystem)
        {
            auto recorded = Record(
                report,
                FileSystemService::Id(),
                FileSystemService::DefineDefault(runtime, options.fileSystemLimits)
            );
            if (!recorded)
            {
                return recorded.GetError();
            }
        }

        return report;
    }
}
