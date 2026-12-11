#include <nexuswasm/Service.hpp>

#include "ServiceIdentityProbe.hpp"

#include <atomic>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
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

    template<typename T>
    void RequireError(
        const nexus::Result<T>& result,
        const nexus::ErrorCode expected,
        const char*            message
    )
    {
        if (result)
        {
            throw std::runtime_error{ std::string{ message } + ": unexpectedly succeeded" };
        }

        if (result.GetError().Code() != expected)
        {
            throw std::runtime_error{ std::string{ message } + ": " + result.GetError().Message() };
        }
    }

    struct EchoContract final
    {
        struct Request final
        {
            std::uint32_t value;
        };

        struct Response final
        {
            std::uint32_t value;
        };

        static nexus::ServiceId Id()
        {
            return nexus::ServiceId{ "nexus.test.echo" };
        }

        static constexpr std::uint32_t Version() noexcept
        {
            return 3;
        }

        static nexus::ServicePayload Encode(const std::uint32_t value)
        {
            return {
                static_cast<std::uint8_t>(value),
                static_cast<std::uint8_t>(value >> 8),
                static_cast<std::uint8_t>(value >> 16),
                static_cast<std::uint8_t>(value >> 24)
            };
        }

        static nexus::Result<std::uint32_t> Decode(const nexus::ServicePayload& payload)
        {
            if (payload.size() != 4)
            {
                return nexus::Error{
                    nexus::ErrorCode::InvalidServiceRequest,
                    "Echo payload must be four bytes."
                };
            }

            return (
                static_cast<std::uint32_t>(payload[0]) |
                (static_cast<std::uint32_t>(payload[1]) << 8) |
                (static_cast<std::uint32_t>(payload[2]) << 16) |
                (static_cast<std::uint32_t>(payload[3]) << 24)
            );
        }

        static nexus::Result<nexus::ServicePayload> EncodeRequest(const Request& request)
        {
            return Encode(request.value);
        }

        static nexus::Result<Request> DecodeRequest(const nexus::ServicePayload& payload)
        {
            auto value = Decode(payload);
            if (!value)
            {
                return value.GetError();
            }

            return Request{ value.Value() };
        }

        static nexus::Result<nexus::ServicePayload> EncodeResponse(const Response& response)
        {
            return Encode(response.value);
        }

        static nexus::Result<Response> DecodeResponse(const nexus::ServicePayload& payload)
        {
            auto value = Decode(payload);
            if (!value)
            {
                return value.GetError();
            }

            return Response{ value.Value() };
        }
    };

    const nexus::FrontendId frontendA{ "test.frontend.a", 1 };
    const nexus::FrontendId frontendB{ "test.frontend.b", 7 };

    nexus::ServiceDefinition Definition()
    {
        return nexus::ServiceDefinition{
            EchoContract::Id(),
            EchoContract::Version(),
            { "echo", "inspect" }
        };
    }

    void Register(const nexus::ServiceScope& root)
    {
        RequireResult(root.RegisterService(Definition()));
        RequireResult(root.RegisterFrontend(nexus::test::ServiceIdentityFromSharedLibrary(), frontendA));
        RequireResult(root.RegisterFrontend(EchoContract::Id(), frontendB));
    }

    void Grant(
        const nexus::ServiceScope& scope,
        const std::uint64_t        maxCalls,
        std::vector<std::string>   operations = { "echo", "inspect" },
        const std::size_t          maxBytes = 4
    )
    {
        RequireResult(scope.SetCapability(
            EchoContract::Id(),
            nexus::Capability::Granted,
            nexus::ServicePolicy{ std::move(operations), maxBytes, maxCalls }
        ));
    }

    nexus::Result<EchoContract::Response> Echo(
        const nexus::ServiceScope& scope,
        const nexus::FrontendId&   frontend = frontendA,
        const std::string_view     operation = "echo"
    )
    {
        return nexus::DispatchTyped<EchoContract>(scope, frontend, operation, EchoContract::Request{ 42 });
    }

    // Two independently versioned host-side ABI adapters encode distinct
    // input layouts into the same semantic contract.
    nexus::Result<EchoContract::Response> FrontendA(
        const nexus::ServiceScope& scope,
        const std::uint32_t        value
    )
    {
        return nexus::DispatchTyped<EchoContract>(scope, frontendA, "echo", EchoContract::Request{ value });
    }

    nexus::Result<EchoContract::Response> FrontendB(
        const nexus::ServiceScope& scope,
        const std::uint16_t        high,
        const std::uint16_t        low
    )
    {
        const auto value = (static_cast<std::uint32_t>(high) << 16) | static_cast<std::uint32_t>(low);
        return nexus::DispatchTyped<EchoContract>(scope, frontendB, "echo", EchoContract::Request{ value });
    }

    std::uint64_t Used(const nexus::ServiceScope& scope)
    {
        return Take(scope.GetResourceAccount(EchoContract::Id())).usedCalls;
    }

    void TestRegistryAndPrecedence()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        auto instance = Take(program.CreateChild());
        auto sibling = Take(program.CreateChild());
        auto isolated = Take(nexus::ServiceScope::CreateRoot());

        Require(nexus::test::ServiceIdentityFromSharedLibrary() == EchoContract::Id(), "Service identity changed across DSO boundary");
        Require(!(Take(root.Identity()) == Take(isolated.Identity())), "Runtime scope identity collided");
        RequireError(instance.CreateChild(), nexus::ErrorCode::InvalidState, "Instance accepted a child");
        RequireError(realm.RegisterService(Definition()), nexus::ErrorCode::ServiceConfigurationConflict, "Child registered a service");
        RequireError(root.RegisterService({ nexus::ServiceId{ "bad name" }, 1, { "echo" } }), nexus::ErrorCode::InvalidServiceDefinition, "Invalid name accepted");
        RequireError(root.RegisterService({ EchoContract::Id(), 1, { "echo", "echo" } }), nexus::ErrorCode::InvalidServiceDefinition, "Duplicate operation accepted");
        RequireError(root.RegisterService({ EchoContract::Id(), 0, { "echo" } }), nexus::ErrorCode::InvalidServiceDefinition, "Zero version accepted");
        Register(root);
        RequireError(root.RegisterService(Definition()), nexus::ErrorCode::DuplicateService, "Duplicate service accepted");
        RequireError(root.RegisterFrontend(EchoContract::Id(), frontendA), nexus::ErrorCode::DuplicateServiceFrontend, "Duplicate frontend accepted");
        RequireError(realm.RegisterFrontend(EchoContract::Id(), frontendA), nexus::ErrorCode::ServiceConfigurationConflict, "Child registered a frontend");
        RequireError(root.RegisterFrontend(EchoContract::Id(), { "test.invalid", 0 }), nexus::ErrorCode::InvalidServiceDefinition, "Zero frontend ABI accepted");
        RequireError(Echo(isolated), nexus::ErrorCode::ServiceNotFound, "Service registry crossed Runtime boundary");

        std::vector<nexus::RequestContext> seen;
        auto install = [&](const nexus::ServiceScope& scope, const std::uint32_t offset)
        {
            RequireResult(nexus::DefineTypedProvider<EchoContract>(scope,
                [&, offset](const nexus::RequestContext& context, const EchoContract::Request& request)
                -> nexus::Result<EchoContract::Response>
                {
                    seen.push_back(context);
                    return EchoContract::Response{ request.value + offset };
                }
            ));
        };

        Grant(realm, 20);
        install(root, 1);
        RequireError(Echo(instance), nexus::ErrorCode::ServiceCapabilityDenied, "Child grant bypassed missing root grant");
        Require(seen.empty() && Used(root) == 0 && Used(instance) == 0, "Denied request reached provider or charged usage");

        Require(Take(root.GetResourceAccount(EchoContract::Id())).maxCalls == 0, "Default-denied root has nonzero call limit");
        Grant(root, 20);
        RequireError(root.SetCapability(EchoContract::Id(), nexus::Capability::Granted, {}), nexus::ErrorCode::ServiceConfigurationConflict, "Capability was replaced");
        RequireError(root.DefineProvider(EchoContract::Id(), EchoContract::Version(), {}), nexus::ErrorCode::InvalidServiceDefinition, "Empty provider accepted");
        RequireError(root.DefineProvider(EchoContract::Id(), 99, [](const auto&, const auto&) -> nexus::Result<nexus::ServicePayload> { return nexus::ServicePayload{}; }), nexus::ErrorCode::ServiceContractMismatch, "Wrong provider contract accepted");
        RequireError(Echo(instance, { frontendA.name, 99 }), nexus::ErrorCode::ServiceFrontendNotFound, "Unregistered frontend version accepted");
        RequireError(Echo(instance, frontendA, "unknown"), nexus::ErrorCode::InvalidServiceRequest, "Unregistered operation accepted");
        auto invalid = nexus::ServiceRequest{ EchoContract::Id(), 99, frontendA, "echo", EchoContract::Encode(42) };
        RequireError(instance.Dispatch(invalid), nexus::ErrorCode::ServiceContractMismatch, "Wrong request contract accepted");
        Require(seen.empty() && Used(root) == 0, "Invalid request reached provider or charged usage");

        Require(Take(FrontendA(instance, 42)).value == 43, "Runtime provider not selected");
        Require(seen.back().provider == Take(root.Identity()), "Wrong Runtime provider identity");
        Require(seen.back().origin == Take(instance.Identity()), "Wrong origin identity");
        Require(seen.back().accounts.size() == 4, "Missing hierarchical accounting snapshot");
        Require(seen.back().accounts.front().scope == Take(root.Identity()), "Wrong root account");
        Require(seen.back().accounts.back().scope == Take(instance.Identity()), "Wrong instance account");

        install(realm, 2);
        Require(Take(FrontendB(instance, 0, 42)).value == 44, "Realm override not selected");
        Require(seen.back().frontend == frontendB && seen.back().service == EchoContract::Id(), "Frontend changed semantic service identity");
        Require(seen.back().contractVersion == 3 && seen.back().provider == Take(realm.Identity()), "Incorrect realm dispatch context");

        install(program, 3);
        Require(Take(Echo(instance)).value == 45, "Program override not selected");
        Require(seen.back().provider == Take(program.Identity()), "Incorrect Program provider context");
        install(instance, 4);
        Require(Take(Echo(instance)).value == 46, "Instance override not selected");
        Require(seen.back().provider == Take(instance.Identity()), "Incorrect Instance provider context");
        Require(Take(Echo(sibling)).value == 45, "Instance override leaked to sibling");
        Require(seen.back().origin == Take(sibling.Identity()), "Sibling origin leaked");
        Require(Used(root) == 5 && Used(realm) == 5 && Used(program) == 5 && Used(instance) == 4 && Used(sibling) == 1, "Account totals do not follow the hierarchy");

        auto alias = instance;
        auto moved = std::move(alias);
        RequireError(alias.Identity(), nexus::ErrorCode::InvalidState, "Moved-from scope is usable");
        Require(Take(moved.Identity()) == Take(instance.Identity()) && Used(moved) == Used(instance), "Copied scope created new authority/accounting");
        nexus::ServiceScope empty;
        RequireError(empty.Dispatch(invalid), nexus::ErrorCode::InvalidState, "Empty scope dispatched");
    }

    void TestAuthorizationAndQuota()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        auto first = Take(program.CreateChild());
        auto second = Take(program.CreateChild());
        auto third = Take(program.CreateChild());
        auto otherProgram = Take(realm.CreateChild());
        auto otherInstance = Take(otherProgram.CreateChild());
        auto otherRealm = Take(root.CreateChild());
        auto separateProgram = Take(otherRealm.CreateChild());
        auto separateInstance = Take(separateProgram.CreateChild());

        Register(root);
        Grant(root, 4);
        Grant(realm, 3, { "echo" }, 4);
        Grant(program, 2, { "echo", "inspect" }, 999);
        Grant(first, 1);
        Grant(second, 1);

        RequireError(Echo(first), nexus::ErrorCode::ServiceProviderNotFound, "Absent provider was not rejected");
        Require(Used(root) == 0 && Used(first) == 0, "Absent provider charged usage");

        std::size_t invocations = 0;
        std::vector<nexus::RequestContext> seen;
        RequireResult(nexus::DefineTypedProvider<EchoContract>(root,
            [&](const nexus::RequestContext& context, const EchoContract::Request& request) -> nexus::Result<EchoContract::Response>
            {
                ++invocations;
                seen.push_back(context);
                return EchoContract::Response{ request.value };
            }
        ));

        auto deniedRealm = Take(root.CreateChild());
        auto deniedProgram = Take(deniedRealm.CreateChild());
        auto deniedInstance = Take(deniedProgram.CreateChild());
        RequireResult(deniedRealm.SetCapability(EchoContract::Id(), nexus::Capability::Denied, {}));
        Grant(deniedInstance, 1000);
        RequireError(Echo(deniedInstance), nexus::ErrorCode::ServiceCapabilityDenied, "Descendant bypassed explicit parent denial");
        RequireError(Echo(first, frontendA, "inspect"), nexus::ErrorCode::ServicePolicyDenied, "Child widened operation policy");
        RequireError(first.Dispatch({ EchoContract::Id(), 3, frontendA, "echo", { 1, 2, 3, 4, 5 } }), nexus::ErrorCode::ServicePolicyDenied, "Oversized request bypassed policy");
        Require(invocations == 0 && Used(root) == 0, "Denied requests reached provider or charged ancestor");

        Require(Take(Echo(first)).value == 42, "First dispatch failed");
        Require(seen.back().effectivePolicy.operations == std::vector<std::string>{ "echo" }, "Policy intersection is wrong");
        Require(seen.back().effectivePolicy.maxRequestBytes == 4 && seen.back().effectivePolicy.maxCalls == 1, "Effective limits are wrong");
        RequireError(Echo(first), nexus::ErrorCode::ServiceQuotaExceeded, "Instance quota bypassed");
        Require(Take(Echo(second)).value == 42, "Second instance dispatch failed");
        RequireError(Echo(third), nexus::ErrorCode::ServiceQuotaExceeded, "Sibling bypassed Program quota");
        Require(Take(Echo(otherInstance)).value == 42, "Other Program dispatch failed");
        RequireError(Echo(otherInstance), nexus::ErrorCode::ServiceQuotaExceeded, "Realm quota bypassed");
        Require(Take(Echo(separateInstance)).value == 42, "Separate Realm dispatch failed");
        RequireError(Echo(separateInstance), nexus::ErrorCode::ServiceQuotaExceeded, "Runtime quota bypassed");
        Require(invocations == 4 && Used(root) == 4 && Used(realm) == 3 && Used(program) == 2, "Hierarchical accounting is incorrect");
        Require(Used(first) == 1 && Used(second) == 1 && Used(third) == 0 && Used(otherInstance) == 1 && Used(separateInstance) == 1, "Denied call partially charged an account");
    }

    void TestFailureAndLifetime()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        auto instance = Take(program.CreateChild());
        Register(root);
        Grant(root, 5);

        auto token = std::make_shared<int>(42);
        std::weak_ptr<int> observed = token;
        std::size_t invocations = 0;
        RequireResult(nexus::DefineTypedProvider<EchoContract>(root,
            [token, &invocations](const nexus::RequestContext&, const EchoContract::Request&) -> nexus::Result<EchoContract::Response>
            {
                ++invocations;
                if (invocations == 1)
                {
                    return nexus::Error{ nexus::ErrorCode::ServiceProviderFailed, "Reference provider failed." };
                }

                if (invocations == 2)
                {
                    throw std::runtime_error{ "Reference provider exception." };
                }

                return EchoContract::Response{ static_cast<std::uint32_t>(*token) };
            }
        ));
        token.reset();

        RequireError(instance.Dispatch({ EchoContract::Id(), 3, frontendA, "echo", { 1, 2, 3 } }), nexus::ErrorCode::InvalidServiceRequest, "Malformed payload accepted");
        Require(invocations == 0 && Used(root) == 1, "Typed decoding invoked business provider or did not account attempt");
        RequireError(Echo(instance), nexus::ErrorCode::ServiceProviderFailed, "Provider failure not propagated");
        RequireError(Echo(instance), nexus::ErrorCode::ServiceProviderFailed, "Provider exception escaped dispatch");
        Require(Take(Echo(instance)).value == 42, "Provider did not recover after failure");
        Require(invocations == 3 && Used(instance) == 4, "Failed dispatched attempts were not charged");

        root = {};
        realm = {};
        program = {};
        Require(!observed.expired(), "Ancestor provider died while descendant remained alive");
        Require(Take(Echo(instance)).value == 42, "Descendant could not use retained provider");
        RequireError(Echo(instance), nexus::ErrorCode::ServiceQuotaExceeded, "Provider lifetime reset ancestor quota");
        instance = {};
        Require(observed.expired(), "Provider leaked after last scope was released");
    }

    void TestServiceIsolation()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        auto instance = Take(program.CreateChild());
        Register(root);
        Grant(root, 1);

        const nexus::ServiceId other{ "host.custom.other" };
        RequireResult(root.RegisterService({ other, 11, { "read" } }));
        RequireResult(root.RegisterFrontend(other, frontendA));

        std::size_t invocations = 0;
        RequireResult(root.DefineProvider(other, 11,
            [&](const nexus::RequestContext& context, const nexus::ServicePayload&) -> nexus::Result<nexus::ServicePayload>
            {
                ++invocations;
                Require(context.service == other && context.contractVersion == 11, "Unrelated service identity leaked");
                Require(context.effectivePolicy.operations == std::vector<std::string>{ "read" }, "Unrelated service policy leaked");
                Require(context.accounts.front().usedCalls == 1, "Unrelated service usage leaked");
                return nexus::ServicePayload{ 11 };
            }
        ));
        RequireResult(nexus::DefineTypedProvider<EchoContract>(root,
            [](const nexus::RequestContext&, const EchoContract::Request& request) -> nexus::Result<EchoContract::Response>
            {
                return EchoContract::Response{ request.value };
            }
        ));

        Require(Take(Echo(instance)).value == 42, "First service did not dispatch");
        const nexus::ServiceRequest request{ other, 11, frontendA, "read", {} };
        RequireError(instance.Dispatch(request), nexus::ErrorCode::ServiceCapabilityDenied, "Grant for one service authorized another service");
        Require(invocations == 0 && Take(root.GetResourceAccount(other)).usedCalls == 0, "Another service charged usage or invoked provider");
        RequireResult(root.SetCapability(other, nexus::Capability::Granted, nexus::ServicePolicy{ { "read" }, 0, 1 }));
        Require(Take(instance.Dispatch(request)) == nexus::ServicePayload{ 11 }, "Custom service failed after grant");
        Require(Used(root) == 1 && Take(root.GetResourceAccount(other)).usedCalls == 1, "Service accounting is not isolated");
    }

    void TestConcurrentAccounting()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto firstProgram = Take(realm.CreateChild());
        auto secondProgram = Take(realm.CreateChild());
        auto first = Take(firstProgram.CreateChild());
        auto second = Take(secondProgram.CreateChild());
        Register(root);
        Grant(root, 1000);
        Grant(realm, 100);

        std::atomic<std::size_t> invoked{ 0 };
        std::atomic<std::size_t> accepted{ 0 };
        std::atomic<std::size_t> rejected{ 0 };
        std::atomic<std::size_t> unexpected{ 0 };
        RequireResult(nexus::DefineTypedProvider<EchoContract>(root,
            [&](const nexus::RequestContext&, const EchoContract::Request& request) -> nexus::Result<EchoContract::Response>
            {
                ++invoked;
                return EchoContract::Response{ request.value };
            }
        ));

        auto run = [&](const nexus::ServiceScope& scope)
        {
            for (std::size_t i = 0; i < 100; ++i)
            {
                auto result = Echo(scope);
                if (result && result.Value().value == 42)
                {
                    ++accepted;
                }
                else if (!result && result.GetError().Code() == nexus::ErrorCode::ServiceQuotaExceeded)
                {
                    ++rejected;
                }
                else
                {
                    ++unexpected;
                }
            }
        };

        std::thread a{ run, first };
        std::thread b{ run, second };
        a.join();
        b.join();

        Require(accepted == 100 && rejected == 100 && unexpected == 0 && invoked == 100, "Concurrent sibling calls bypassed quota");
        Require(Used(root) == 100 && Used(realm) == 100 && Used(first) + Used(second) == 100, "Concurrent accounting totals are wrong");
    }

    void TestReentrantProvider()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        auto instance = Take(program.CreateChild());
        Register(root);
        Grant(root, 2);

        // The callback deliberately dispatches once through the same tree.
        // Keep only a temporary reference; capturing a scope by value in its
        // own provider could create a shared-ownership cycle.
        RequireResult(nexus::DefineTypedProvider<EchoContract>(root,
            [&](const nexus::RequestContext& context, const EchoContract::Request& request) -> nexus::Result<EchoContract::Response>
            {
                if (context.operation == "echo")
                {
                    return Echo(instance, frontendB, "inspect");
                }

                return EchoContract::Response{ request.value };
            }
        ));

        Require(Take(Echo(instance)).value == 42 && Used(root) == 2, "Reentrant provider deadlocked or bypassed quota");
        RequireError(Echo(instance), nexus::ErrorCode::ServiceQuotaExceeded, "Reentrant call was not accounted");
    }
}

int main()
{
    try
    {
        TestRegistryAndPrecedence();
        TestAuthorizationAndQuota();
        TestFailureAndLifetime();
        TestServiceIsolation();
        TestConcurrentAccounting();
        TestReentrantProvider();

        std::cout
            << "NexusWasm service foundation OK\n"
            << "  semantic identity across shared-library boundary\n"
            << "  typed contract and independent frontend ABI versions\n"
            << "  default denial and scoped provider precedence\n"
            << "  restrictive policy intersection and hierarchical quota\n"
            << "  lifetime, provider failure, reentrancy and concurrent accounting\n";

        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "FAILED: " << exception.what() << '\n';
        return 1;
    }
}
