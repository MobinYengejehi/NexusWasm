#include <nexuswasm/WasiServices.hpp>

#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
    void Require(const bool condition, const char* message)
    {
        if (!condition)
        {
            throw std::runtime_error{ message };
        }
    }

    template<typename T>
    T Take(nexus::Result<T> result)
    {
        if (!result)
        {
            throw std::runtime_error{ result.GetError().Message() };
        }
        return std::move(result).Value();
    }

    void RequireResult(const nexus::Result<void>& result)
    {
        if (!result)
        {
            throw std::runtime_error{ result.GetError().Message() };
        }
    }

    void TestRegisteredServiceContracts()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        RequireResult(nexus::RegisterWasiServices(root));
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        auto instance = Take(program.CreateChild());

        std::size_t argumentCalls = 0;
        std::size_t environmentCalls = 0;
        std::size_t clockCalls = 0;
        std::size_t randomCalls = 0;
        std::size_t inputCalls = 0;

        RequireResult(nexus::ArgumentsService::DefineProvider(root,
            [&argumentCalls](const nexus::RequestContext& context) -> nexus::Result<std::vector<std::string>>
            {
                ++argumentCalls;
                Require(context.operation == "args_get", "Arguments operation identity");
                return std::vector<std::string>{ "program", "--mode", "safe" };
            }
        ));
        RequireResult(nexus::EnvironmentService::DefineProvider(root,
            [&environmentCalls](const nexus::RequestContext& context) -> nexus::Result<nexus::WasiEnvironment>
            {
                ++environmentCalls;
                Require(context.operation == "environ_get", "Environment operation identity");
                return nexus::WasiEnvironment{ { "APP_MODE", "safe" }, { "LANG", "C" } };
            }
        ));
        RequireResult(nexus::ClockService::DefineProvider(root,
            [&clockCalls](const nexus::RequestContext& context, const nexus::WasiClockRequest& request) -> nexus::Result<std::uint64_t>
            {
                ++clockCalls;
                Require(context.service == nexus::ClockService::Id(), "Clock service identity");
                if (request.resolution)
                {
                    Require(context.operation == "clock_res_get", "Clock resolution operation");
                    return std::uint64_t{ 100 };
                }
                Require(context.operation == "clock_time_get", "Clock time operation");
                Require(request.precisionNanoseconds == 5, "Clock precision");
                return request.clock == nexus::WasiClockId::Realtime ? std::uint64_t{ 123456 } : std::uint64_t{ 654321 };
            }
        ));
        RequireResult(nexus::RandomService::DefineProvider(root,
            [&randomCalls](const nexus::RequestContext& context, const std::uint32_t count) -> nexus::Result<nexus::ServicePayload>
            {
                ++randomCalls;
                Require(context.service == nexus::RandomService::Id(), "Random service identity");
                nexus::ServicePayload bytes(count);
                for (std::size_t i = 0; i < bytes.size(); ++i)
                {
                    bytes[i] = static_cast<std::uint8_t>(i ^ 0xa5);
                }
                return bytes;
            }
        ));
        RequireResult(nexus::StandardInputService::DefineProvider(root,
            [&inputCalls](const nexus::RequestContext& context, const std::uint32_t maxByteCount) -> nexus::Result<nexus::ServicePayload>
            {
                ++inputCalls;
                Require(context.service == nexus::StandardInputService::Id(), "Standard input service identity");
                Require(context.operation == "stdin", "Standard input operation");
                Require(maxByteCount == 4, "Standard input maximum byte count");
                return nexus::ServicePayload{ 0x41, 0x00, 0xff };
            }
        ));

        RequireResult(root.SetCapability(nexus::ArgumentsService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "args_get", "args_sizes_get" }, 16, 10 }));
        RequireResult(root.SetCapability(nexus::EnvironmentService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "environ_get", "environ_sizes_get" }, 16, 10 }));
        RequireResult(root.SetCapability(nexus::ClockService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "clock_time_get", "clock_res_get" }, 32, 10 }));
        RequireResult(root.SetCapability(nexus::RandomService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "random_get" }, 16, 10 }));
        RequireResult(root.SetCapability(nexus::StandardInputService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "stdin" }, 4, 10 }));

        const auto frontend = nexus::ArgumentsService::WasiPreview1Frontend();
        const auto arguments = Take(nexus::ArgumentsService::Get(instance, frontend));
        Require(arguments == std::vector<std::string>{ "program", "--mode", "safe" }, "Arguments round trip");
        const auto environment = Take(nexus::EnvironmentService::Get(instance, nexus::EnvironmentService::WasiPreview1Frontend()));
        Require(environment == nexus::WasiEnvironment{ { "APP_MODE", "safe" }, { "LANG", "C" } }, "Environment round trip");
        Require(Take(nexus::ClockService::GetTime(instance, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::Realtime, 5)) == 123456, "Realtime clock round trip");
        Require(Take(nexus::ClockService::GetResolution(instance, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::Monotonic)) == 100, "Clock resolution round trip");
        Require(Take(nexus::RandomService::GetBytes(instance, nexus::RandomService::WasiPreview1Frontend(), 4)) == nexus::ServicePayload{ 0xa5, 0xa4, 0xa7, 0xa6 }, "Random bytes round trip");

        Require(argumentCalls == 1 && environmentCalls == 1 && clockCalls == 2 && randomCalls == 1, "Provider dispatch counts");
        Require(Take(root.GetResourceAccount(nexus::ArgumentsService::Id())).usedCalls == 1, "Arguments call accounting");
        Require(Take(root.GetResourceAccount(nexus::EnvironmentService::Id())).usedCalls == 1, "Environment call accounting");
        Require(Take(root.GetResourceAccount(nexus::ClockService::Id())).usedCalls == 2, "Clock call accounting");
        Require(Take(root.GetResourceAccount(nexus::RandomService::Id())).usedCalls == 1, "Random call accounting");
        Require(Take(nexus::StandardInputService::Read(instance, nexus::StandardInputService::WasiPreview1Frontend(), 4)) ==
            nexus::ServicePayload{ 0x41, 0x00, 0xff }, "Standard input binary round trip");
        Require(inputCalls == 1, "Standard input provider call count");
        Require(Take(root.GetResourceAccount(nexus::StandardInputService::Id())).usedCalls == 1,
            "Standard input call accounting");

        auto restricted = Take(program.CreateChild());
        RequireResult(restricted.SetCapability(nexus::ClockService::Id(), nexus::Capability::Denied, {}));
        auto denied = nexus::ClockService::GetTime(restricted, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::Realtime, 0);
        Require(!denied && denied.GetError().Code() == nexus::ErrorCode::ServiceCapabilityDenied, "Explicit clock denial was bypassed");
        Require(clockCalls == 2, "Denied clock request reached provider");
        RequireResult(restricted.SetCapability(nexus::StandardInputService::Id(), nexus::Capability::Denied, {}));
        auto deniedInput = nexus::StandardInputService::Read(restricted, nexus::StandardInputService::WasiPreview1Frontend(), 4);
        Require(!deniedInput && deniedInput.GetError().Code() == nexus::ErrorCode::ServiceCapabilityDenied,
            "Explicit standard input denial was bypassed");
        Require(inputCalls == 1, "Denied standard input reached provider");
    }

    void TestProviderAndContractFailures()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        RequireResult(nexus::RegisterWasiServices(root));
        RequireResult(root.SetCapability(nexus::RandomService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "random_get" }, 16, 4 }));
        RequireResult(nexus::RandomService::DefineProvider(root,
            [](const nexus::RequestContext&, const std::uint32_t count) -> nexus::Result<nexus::ServicePayload>
            {
                return nexus::ServicePayload(count == 0 ? 0 : count - 1, 0);
            }
        ));
        auto malformed = nexus::RandomService::GetBytes(root, nexus::RandomService::WasiPreview1Frontend(), 4);
        Require(!malformed && malformed.GetError().Code() == nexus::ErrorCode::ServiceProviderFailed, "Wrong random response length accepted");

        auto other = Take(nexus::ServiceScope::CreateRoot());
        RequireResult(nexus::RegisterWasiServices(other));
        RequireResult(other.SetCapability(nexus::EnvironmentService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "environ_get" }, 16, 4 }));
        RequireResult(nexus::EnvironmentService::DefineProvider(other,
            [](const nexus::RequestContext&) -> nexus::Result<nexus::WasiEnvironment>
            {
                return nexus::WasiEnvironment{ { "BAD=NAME", "value" } };
            }
        ));
        auto invalid = nexus::EnvironmentService::Get(other, nexus::EnvironmentService::WasiPreview1Frontend());
        Require(!invalid && invalid.GetError().Code() == nexus::ErrorCode::InvalidServiceRequest, "Invalid environment name accepted");

        auto oversizedInput = Take(nexus::ServiceScope::CreateRoot());
        RequireResult(nexus::RegisterWasiServices(oversizedInput));
        RequireResult(oversizedInput.SetCapability(nexus::StandardInputService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "stdin" }, 4, 4 }));
        RequireResult(nexus::StandardInputService::DefineProvider(oversizedInput,
            [](const nexus::RequestContext&, const std::uint32_t) -> nexus::Result<nexus::ServicePayload>
            {
                return nexus::ServicePayload{ 1, 2, 3, 4, 5 };
            }
        ));
        auto oversized = nexus::StandardInputService::Read(oversizedInput, nexus::StandardInputService::WasiPreview1Frontend(), 4);
        Require(!oversized && oversized.GetError().Code() == nexus::ErrorCode::ServiceProviderFailed,
            "Oversized standard input provider response accepted");

        auto noProvider = Take(nexus::ServiceScope::CreateRoot());
        RequireResult(nexus::RegisterWasiServices(noProvider));
        RequireResult(noProvider.SetCapability(nexus::ClockService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "clock_time_get" }, 16, 4 }));
        auto missing = nexus::ClockService::GetTime(noProvider, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::Realtime, 0);
        Require(!missing && missing.GetError().Code() == nexus::ErrorCode::ServiceProviderNotFound, "Missing provider was not reported");
    }
}

int main()
{
    try
    {
        TestRegisteredServiceContracts();
        TestProviderAndContractFailures();
        std::cout << "WASI semantic service tests passed.\n";
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
