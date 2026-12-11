#include <nexuswasm/AsyncInstantiation.hpp>
#include <nexuswasm/ExecutionDomain.hpp>
#include <nexuswasm/Instance.hpp>
#include <nexuswasm/Module.hpp>
#include <nexuswasm/Program.hpp>
#include <nexuswasm/Realm.hpp>
#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/Service.hpp>

#include "TestWat.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace
{
    const nexus::ServiceId service{ "nexus.test.runtime-service" };
    const nexus::FrontendId frontend{ "test.host", 1 };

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

    void Register(const nexus::ServiceScope& root)
    {
        RequireResult(root.RegisterService({ service, 1, { "read" } }));
        RequireResult(root.RegisterFrontend(service, frontend));
        RequireResult(root.SetCapability(service, nexus::Capability::Granted, nexus::ServicePolicy{ { "read" }, 0, 100 }));
    }

    void DefineProvider(
        const nexus::ServiceScope& scope,
        const std::uint8_t          marker
    )
    {
        const auto expected = Take(scope.Identity());

        RequireResult(scope.DefineProvider(service, 1,
            [expected, marker](const nexus::RequestContext& context, const nexus::ServicePayload&) -> nexus::Result<nexus::ServicePayload>
            {
                if (!(context.provider == expected))
                {
                    return nexus::Error{
                        nexus::ErrorCode::ServiceProviderFailed,
                        "Incorrect provider scope."
                    };
                }

                return nexus::ServicePayload{ marker };
            }
        ));
    }

    nexus::Result<nexus::ServicePayload> Read(const nexus::ServiceScope& scope)
    {
        return scope.Dispatch({ service, 1, frontend, "read", {} });
    }

    void TestRuntimeHierarchy()
    {
        auto runtime = Take(nexus::Runtime::Create());
        auto root = Take(runtime.Services());
        Register(root);
        DefineProvider(root, 1);

        auto realm = Take(runtime.CreateRealm());
        auto realmScope = Take(realm.Services());
        DefineProvider(realmScope, 2);

        auto program = Take(realm.CreateProgram());
        auto programScope = Take(program.Services());
        DefineProvider(programScope, 3);

        auto module = Take(runtime.Compile(nexus::test::WatFileToWasm("add.wat")));
        auto direct = Take(program.MainDomain().Instantiate(module));
        auto second = Take(program.MainDomain().Instantiate(module));
        auto directScope = Take(direct.Services());
        auto secondScope = Take(second.Services());
        Require(!(Take(directScope.Identity()) == Take(secondScope.Identity())), "Direct instances share an authority/accounting identity");
        Require(Take(directScope.Identity()).kind == nexus::ServiceScopeKind::Instance, "Direct instance has wrong scope kind");
        Require(Take(Read(directScope)) == nexus::ServicePayload{ 3 }, "Program provider was not inherited");
        DefineProvider(directScope, 4);
        Require(Take(Read(directScope)) == nexus::ServicePayload{ 4 }, "Instance override failed");
        Require(Take(Read(secondScope)) == nexus::ServicePayload{ 3 }, "Instance override leaked to another native instance");

        RequireResult(program.AddModule("first", module));
        RequireResult(program.AddModule("second", module));
        RequireResult(program.Instantiate());

        auto graph = Take(program.GetInstance("first"));
        auto graphAgain = Take(program.GetInstance("first"));
        auto graphOther = Take(program.GetInstance("second"));
        auto graphScope = Take(graph.Services());
        auto graphAgainScope = Take(graphAgain.Services());
        auto graphOtherScope = Take(graphOther.Services());

        Require(Take(graphScope.Identity()) == Take(graphAgainScope.Identity()), "Repeated graph lookup allocated a new service scope");
        Require(!(Take(graphScope.Identity()) == Take(graphOtherScope.Identity())), "Separate graph nodes share a service scope");
        RequireResult(graphScope.SetCapability(service, nexus::Capability::Granted, nexus::ServicePolicy{ { "read" }, 0, 1 }));
        Require(Take(Read(graphScope)) == nexus::ServicePayload{ 3 }, "Graph instance did not inherit Program provider");
        RequireError(Read(graphAgainScope), nexus::ErrorCode::ServiceQuotaExceeded, "Repeated graph lookup bypassed instance quota");
        Require(Take(Read(graphOtherScope)) == nexus::ServicePayload{ 3 }, "Graph sibling unexpectedly shared quota");

        auto asyncInstantiation = Take(program.MainDomain().InstantiateAsync(module));
        bool ready = false;
        for (std::size_t i = 0; i < 64; ++i)
        {
            if (Take(asyncInstantiation.Poll()) == nexus::AsyncPollStatus::Ready)
            {
                ready = true;
                break;
            }
        }

        Require(ready, "Native async instantiation did not finish");
        auto asyncInstance = Take(asyncInstantiation.TakeInstance());
        auto asyncScope = Take(asyncInstance.Services());
        Require(!(Take(asyncScope.Identity()) == Take(directScope.Identity())), "Async instance reused direct instance authority");
        Require(Take(Read(asyncScope)) == nexus::ServicePayload{ 3 }, "Async instance did not inherit Program provider");

        // Service dispatch is a host-only operation in this phase and does
        // not enter the Wasmtime Store or release a native execution lease.
        {
            auto pending = Take(direct.CallAsync<std::int32_t>("add", std::int32_t{ 20 }, std::int32_t{ 22 }));
            Require(Take(Read(directScope)) == nexus::ServicePayload{ 4 }, "Host service dispatch incorrectly depended on Store idle state");
            RequireError(direct.Call<std::int32_t>("add", std::int32_t{ 20 }, std::int32_t{ 22 }), nexus::ErrorCode::StoreBusy, "Service dispatch released native async lease");
            static_cast<void>(pending);
        }

        Require(Take(direct.Call<std::int32_t>("add", std::int32_t{ 20 }, std::int32_t{ 22 })) == 42, "Native async cancellation failed after service dispatch");
        Require(Take(root.GetResourceAccount(service)).usedCalls == 7, "Root did not aggregate all Instance requests");
        Require(Take(programScope.GetResourceAccount(service)).usedCalls == 7, "Program did not aggregate all Instance requests");
        Require(Take(realmScope.GetResourceAccount(service)).usedCalls == 7, "Realm did not aggregate all Instance requests");

        auto otherRealm = Take(runtime.CreateRealm());
        auto otherProgram = Take(otherRealm.CreateProgram());
        auto other = Take(otherProgram.MainDomain().Instantiate(module));
        Require(Take(Read(Take(other.Services()))) == nexus::ServicePayload{ 1 }, "Provider override crossed Realm boundary");

        auto otherRuntime = Take(nexus::Runtime::Create());
        RequireError(Read(Take(otherRuntime.Services())), nexus::ErrorCode::ServiceNotFound, "Runtime service registry is not isolated");

        auto movedRuntime = std::move(runtime);
        RequireError(runtime.Services(), nexus::ErrorCode::InvalidState, "Moved-from Runtime exposes a service scope");
        Require(Take(Take(movedRuntime.Services()).Identity()) == Take(root.Identity()), "Runtime move changed root service identity");
        auto movedRealm = std::move(realm);
        RequireError(realm.Services(), nexus::ErrorCode::InvalidState, "Moved-from Realm exposes a service scope");
        Require(Take(Take(movedRealm.Services()).Identity()) == Take(realmScope.Identity()), "Realm move changed service identity");
        auto movedProgram = std::move(program);
        RequireError(program.Services(), nexus::ErrorCode::InvalidState, "Moved-from Program exposes a service scope");
        Require(Take(Take(movedProgram.Services()).Identity()) == Take(programScope.Identity()), "Program move changed service identity");
        auto movedInstance = std::move(direct);
        RequireError(direct.Services(), nexus::ErrorCode::InvalidState, "Moved-from Instance exposes a service scope");
        Require(Take(Take(movedInstance.Services()).Identity()) == Take(directScope.Identity()), "Instance move changed service identity");
    }

    void TestScopeLifetime()
    {
        std::optional<nexus::Module> compiled;
        std::optional<nexus::Instance> stale;
        nexus::ServiceScope retained;
        std::weak_ptr<int> observed;

        {
            auto runtime = Take(nexus::Runtime::Create());
            auto root = Take(runtime.Services());
            Register(root);

            auto token = std::make_shared<int>(42);
            observed = token;
            RequireResult(root.DefineProvider(service, 1,
                [token](const nexus::RequestContext&, const nexus::ServicePayload&) -> nexus::Result<nexus::ServicePayload>
                {
                    return nexus::ServicePayload{ static_cast<std::uint8_t>(*token) };
                }
            ));

            compiled.emplace(Take(runtime.Compile(nexus::test::WatFileToWasm("add.wat"))));
            auto realm = Take(runtime.CreateRealm());
            {
                auto program = Take(realm.CreateProgram());
                stale.emplace(Take(program.MainDomain().Instantiate(*compiled)));
                retained = Take(stale->Services());
            }

            RequireError(stale->Services(), nexus::ErrorCode::InvalidState, "Expired native instance exposed new service handle");
            RequireError(stale->Call<std::int32_t>("add", std::int32_t{ 20 }, std::int32_t{ 22 }), nexus::ErrorCode::InvalidState, "Service scope retained dead Wasmtime Store");
        }

        Require(!observed.expired(), "Explicit host scope handle lost provider after Runtime wrapper destruction");
        Require(Take(Read(retained)) == nexus::ServicePayload{ 42 }, "Retained host scope cannot dispatch independently of Wasmtime");
        stale.reset();
        retained = {};
        Require(observed.expired(), "Compiled Module kept unrelated service provider alive");
        compiled.reset();
    }
}

int main()
{
    try
    {
        TestRuntimeHierarchy();
        TestScopeLifetime();

        std::cout
            << "NexusWasm service runtime integration OK\n"
            << "  Runtime / Realm / Program / Instance scopes\n"
            << "  direct, graph and async instance creation\n"
            << "  stable graph lookup identity and Store guard\n"
            << "  moved-from and expired object behavior\n";

        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "FAILED: " << exception.what() << '\n';
        return 1;
    }
}
