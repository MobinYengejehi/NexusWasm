#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/ProgramInterop.hpp>

#include "TestWat.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace
{
    using namespace nexus;

    void Require(bool condition, const char* message)
    {
        if (!condition) { throw std::runtime_error{ message }; }
    }

    template<typename T>
    T Take(Result<T> result)
    {
        if (!result) { throw std::runtime_error{ result.GetError().Message() }; }
        return std::move(result).Value();
    }

    void Take(Result<void> result)
    {
        if (!result) { throw std::runtime_error{ result.GetError().Message() }; }
    }

    template<typename T>
    void Deny(Result<T> result, ErrorCode code)
    {
        if (result) { throw std::runtime_error{ "Expected interop error, got success." }; }
        if (result.GetError().Code() != code)
        {
            throw std::runtime_error{ "Wrong interop error: " + result.GetError().Message() };
        }
    }

    const EndpointContract add{ "math.add", 1, { HostValueKind::I32, HostValueKind::I32 }, HostValueKind::I32 };
    const EndpointContract ping{ "ping", 1, {}, HostValueKind::I32 };
    const std::vector<HostValue> operands{ std::int32_t{ 19 }, std::int32_t{ 23 } };

    EndpointHandler Add()
    {
        return [](const auto& args) -> Result<HostValue>
        {
            return HostValue{ std::get<std::int32_t>(args[0]) + std::get<std::int32_t>(args[1]) };
        };
    }

    EndpointHandler Ping()
    {
        return [](const auto&) -> Result<HostValue> { return HostValue{ std::int32_t{ 7 } }; };
    }

    template<typename T>
    void PollReady(T& operation)
    {
        for (std::size_t n = 0; n < 128; ++n)
        {
            if (Take(operation.Poll()) == AsyncPollStatus::Ready) { return; }
        }
        throw std::runtime_error{ "Operation failed to become ready." };
    }

    std::uint64_t Usage(const ServiceScope& scope, const ResourceId& resource)
    {
        return Take(scope.GetResourceUsage(resource)).accounts.back().usedUnits;
    }

    void TestAuthorityAndBudgets(Runtime& runtime)
    {
        auto realm = Take(runtime.CreateRealm());
        auto otherRealm = Take(runtime.CreateRealm());
        auto caller = Take(realm.CreateProgram());
        auto receiver = Take(realm.CreateProgram());
        auto stranger = Take(realm.CreateProgram());
        auto outside = Take(otherRealm.CreateProgram());
        const auto callerId = Take(caller.Identity());
        const auto receiverId = Take(receiver.Identity());

        Require(Take(realm.DiscoverPrograms()).size() == 3, "Wrong Realm discovery count.");
        Require(Take(otherRealm.DiscoverPrograms()).size() == 1, "Cross-Realm discovery leak.");
        Require(Take(realm.DiscoverEndpoints()).empty(), "Unexpected implicit export.");
        Deny(caller.BindEndpoint(receiverId, add), ErrorCode::InteropEndpointNotFound);
        Deny(receiver.PublishEndpoint(add, { Take(outside.Identity()) }, Add()), ErrorCode::InteropCapabilityDenied);
        Deny(receiver.PublishEndpoint(add, { receiverId }, Add()), ErrorCode::InteropCapabilityDenied);
        Deny(receiver.PublishEndpoint({ "bad name", 1, {}, HostValueKind::I32 }, {}, Ping()), ErrorCode::InteropInvalidContract);
        auto invalid = add;
        invalid.parameters[0] = static_cast<HostValueKind>(255);
        Deny(receiver.PublishEndpoint(invalid, { callerId }, Add()), ErrorCode::InteropInvalidContract);
        invalid = add;
        invalid.parameters.resize(65, HostValueKind::I32);
        Deny(receiver.PublishEndpoint(invalid, { callerId }, Add()), ErrorCode::InteropInvalidContract);
        Deny(receiver.PublishEndpoint(add, { callerId }, {}), ErrorCode::InteropInvalidContract);
        Take(receiver.PublishEndpoint(add, { callerId, Take(stranger.Identity()) }, Add(), EndpointPolicy{ 2, 8, 4 }));
        Require(Take(realm.DiscoverEndpoints()).size() == 1, "Endpoint discovery failed.");
        Deny(receiver.PublishEndpoint(add, { callerId }, Add()), ErrorCode::InteropDuplicateEndpoint);
        Deny(outside.BindEndpoint(receiverId, add), ErrorCode::InteropCapabilityDenied);
        auto wrong = add;
        wrong.version = 2;
        Deny(caller.BindEndpoint(receiverId, wrong), ErrorCode::InteropEndpointNotFound);
        wrong = add;
        wrong.result = HostValueKind::I64;
        Deny(caller.BindEndpoint(receiverId, wrong), ErrorCode::InteropContractMismatch);

        auto link = Take(caller.BindEndpoint(receiverId, add, EndpointPolicy{ 1, 8, 4 }));
        auto copy = link;
        Deny(caller.BindEndpoint(receiverId, add), ErrorCode::InteropDuplicateBinding);
        Deny(stranger.DefineInteropImport("bad", "add", copy), ErrorCode::InteropCapabilityDenied);
        Deny(link.Call({ std::int64_t{ 19 }, std::int32_t{ 23 } }), ErrorCode::InteropContractMismatch);
        Deny(link.Call({}), ErrorCode::InteropContractMismatch);
        Require(std::get<std::int32_t>(Take(link.Call(operands))) == 42, "Wrong synchronous result.");
        Deny(copy.Call(operands), ErrorCode::InteropQuotaExceeded);
        const auto second = Take(stranger.BindEndpoint(receiverId, add));
        Require(std::get<std::int32_t>(Take(second.Call(operands))) == 42, "Second caller failed.");
        Deny(second.Call(operands), ErrorCode::InteropQuotaExceeded);

        auto v2 = add;
        v2.version = 2;
        Take(receiver.PublishEndpoint(v2, { callerId }, Add()));
        Require(std::get<std::int32_t>(Take(Take(caller.BindEndpoint(receiverId, v2)).Call(operands))) == 42,
            "Independent endpoint version did not work.");

        Take(receiver.PublishEndpoint(ping, {}, Ping()));
        Deny(caller.BindEndpoint(receiverId, ping), ErrorCode::InteropCapabilityDenied);
        const auto narrow = EndpointContract{ "narrow", 1, add.parameters, add.result };
        Take(receiver.PublishEndpoint(narrow, { callerId }, Add(), EndpointPolicy{ 1, 7, 4 }));
        const auto narrowed = Take(caller.BindEndpoint(receiverId, narrow));
        Deny(narrowed.Call(operands), ErrorCode::InteropPolicyDenied);
        const auto response = EndpointContract{ "response", 1, {}, HostValueKind::I32 };
        Take(receiver.PublishEndpoint(response, { callerId }, Ping()));
        Deny(Take(caller.BindEndpoint(receiverId, response, EndpointPolicy{ 1, 0, 3 })).Call({}),
            ErrorCode::InteropPolicyDenied);
    }

    void TestResourceAdmission(Runtime& runtime)
    {
        auto realm = Take(runtime.CreateRealm());
        auto caller = Take(realm.CreateProgram());
        auto receiver = Take(realm.CreateProgram());
        const auto callerScope = Take(caller.Services());
        const auto receiverScope = Take(receiver.Services());
        const auto realmScope = Take(realm.Services());
        Take(realmScope.SetResourceLimit(InteropResources::OutboundCalls(), 1));
        Take(receiverScope.SetResourceLimit(InteropResources::InboundBytes(), 12));
        Take(receiver.PublishEndpoint(add, { Take(caller.Identity()) }, Add(), EndpointPolicy{ 1, 8, 4 }));
        const auto link = Take(caller.BindEndpoint(Take(receiver.Identity()), add, EndpointPolicy{ 1, 8, 4 }));

        auto anotherCaller = Take(realm.CreateProgram());
        auto anotherReceiver = Take(realm.CreateProgram());
        Take(anotherReceiver.PublishEndpoint(add, { Take(anotherCaller.Identity()) }, Add()));
        const auto second = Take(anotherCaller.BindEndpoint(Take(anotherReceiver.Identity()), add));

        // Last of the four reservations fails; previous three must roll back.
        auto occupied = Take(receiverScope.ReserveResource(InteropResources::InboundBytes(), 1));
        Deny(link.CallAsync(operands), ErrorCode::ResourceLimitExceeded);
        Require(Usage(callerScope, InteropResources::OutboundCalls()) == 0, "Leaked caller call reservation.");
        Require(Usage(callerScope, InteropResources::OutboundBytes()) == 0, "Leaked caller bytes.");
        Require(Usage(receiverScope, InteropResources::InboundCalls()) == 0, "Leaked receiver call reservation.");
        Require(Usage(realmScope, InteropResources::OutboundCalls()) == 0, "Leaked Realm reservation.");
        occupied.Reset();

        auto op = Take(link.CallAsync(operands));
        Require(Usage(callerScope, InteropResources::OutboundBytes()) == 12, "Wrong caller accounting.");
        Require(Usage(receiverScope, InteropResources::InboundBytes()) == 12, "Wrong receiver accounting.");
        Require(Usage(realmScope, InteropResources::InboundCalls()) == 1, "Wrong Realm accounting.");
        Require(Usage(Take(runtime.Services()), InteropResources::OutboundCalls()) == 1, "Wrong Runtime accounting.");
        Deny(link.CallAsync(operands), ErrorCode::InteropBusy);
        Deny(second.CallAsync(operands), ErrorCode::ResourceLimitExceeded);
        Deny(op.TakeResult(), ErrorCode::AsyncOperationNotReady);
        PollReady(op);
        Require(std::get<std::int32_t>(Take(op.TakeResult())) == 42, "Wrong async result.");
        Deny(op.TakeResult(), ErrorCode::AsyncResultAlreadyTaken);
        Require(Usage(receiverScope, InteropResources::InboundBytes()) == 0, "Async completion leaked bytes.");
        Deny(link.Call(operands), ErrorCode::InteropQuotaExceeded);
        Require(std::get<std::int32_t>(Take(second.Call(operands))) == 42, "Realm capacity was not restored.");
    }

    void TestFailureAndLifecycle(Runtime& runtime)
    {
        auto realm = Take(runtime.CreateRealm());
        auto a = Take(realm.CreateProgram());
        auto b = Take(realm.CreateProgram());
        const auto aId = Take(a.Identity());
        const auto bId = Take(b.Identity());
        const auto aScope = Take(a.Services());
        const auto bScope = Take(b.Services());

        Take(a.PublishEndpoint(ping, { bId }, Ping()));
        auto reverse = Take(b.BindEndpoint(aId, ping));
        Take(b.PublishEndpoint(ping, { aId }, [reverse](const auto&) -> Result<HostValue>
        {
            Deny(reverse.Call({}), ErrorCode::InteropBusy);
            return HostValue{ std::int32_t{ 7 } };
        }));
        auto link = Take(a.BindEndpoint(bId, ping));
        Require(std::get<std::int32_t>(Take(link.Call({}))) == 7, "Reentrant call was not safely rejected.");
        Require(std::get<std::int32_t>(Take(reverse.Call({}))) == 7, "Reverse call should recover.");

        const EndpointContract invalid{ "invalid-result", 1, {}, HostValueKind::I32 };
        Take(b.PublishEndpoint(invalid, { aId }, [](const auto&) -> Result<HostValue>
        {
            return HostValue{ std::int64_t{ 1 } };
        }));
        Deny(Take(a.BindEndpoint(bId, invalid)).Call({}), ErrorCode::InteropContractMismatch);
        const EndpointContract throws{ "throws", 1, {}, HostValueKind::I32 };
        Take(b.PublishEndpoint(throws, { aId }, [](const auto&) -> Result<HostValue>
        {
            throw std::runtime_error{ "host exception" };
        }));
        Deny(Take(a.BindEndpoint(bId, throws)).Call({}), ErrorCode::InteropHandlerFailed);
        const EndpointContract wrongCount{ "wrong-count", 1, {}, HostValueKind::I32 };
        Take(b.PublishAsyncEndpoint(wrongCount, { aId }, [](const auto&) -> Result<AsyncHostOperation>
        {
            return AsyncHostOperation{
                [] { return Result<AsyncPollStatus>{ AsyncPollStatus::Ready }; },
                [] { return Result<std::vector<HostValue>>{ std::vector<HostValue>{} }; }
            };
        }, EndpointPolicy{ 1, 0, 4 }));
        auto wrongAsync = Take(a.BindEndpoint(bId, wrongCount));
        auto wrongOp = Take(wrongAsync.CallAsync({}));
        PollReady(wrongOp);
        Deny(wrongOp.TakeResult(), ErrorCode::InteropContractMismatch);
        Deny(wrongAsync.CallAsync({}), ErrorCode::InteropQuotaExceeded);

        const EndpointContract delayed{ "delayed", 1, {}, HostValueKind::I32 };
        auto destroyed = std::make_shared<int>(0);
        Take(b.PublishAsyncEndpoint(delayed, { aId }, [destroyed](const auto&) -> Result<AsyncHostOperation>
        {
            auto guard = std::shared_ptr<int>(new int{ 0 }, [destroyed](int* p)
            {
                delete p;
                ++*destroyed;
            });
            return AsyncHostOperation{
                [guard] { return Result<AsyncPollStatus>{ AsyncPollStatus::Pending }; },
                [] { return Result<std::vector<HostValue>>{ std::vector<HostValue>{ std::int32_t{ 7 } } }; }
            };
        }));
        auto async = Take(a.BindEndpoint(bId, delayed));
        Deny(async.Call({}), ErrorCode::StoreRequiresAsync);
        Deny(async.CallAsync({}, std::chrono::steady_clock::now()), ErrorCode::InteropDeadlineExceeded);

        {
            auto pending = Take(async.CallAsync({}));
            Require(Take(pending.Poll()) == AsyncPollStatus::Pending, "Operation should suspend.");
            pending.Cancel();
            Require(Take(pending.Poll()) == AsyncPollStatus::Ready, "Cancelled operation not terminal.");
            Deny(pending.TakeResult(), ErrorCode::InteropCancelled);
        }
        Require(*destroyed == 1, "Cancellation did not destroy continuation.");
        Require(Usage(aScope, InteropResources::OutboundCalls()) == 0, "Cancelled call leaked reservation.");
        {
            auto pending = Take(async.CallAsync({}));
            Require(Take(pending.Poll()) == AsyncPollStatus::Pending, "Operation should suspend.");
        }
        Require(*destroyed == 2, "Dropped call did not destroy continuation.");
        {
            auto pending = Take(async.CallAsync({}, std::chrono::steady_clock::now() + std::chrono::milliseconds{ 100 }));
            std::this_thread::sleep_for(std::chrono::milliseconds{ 110 });
            PollReady(pending);
            Deny(pending.TakeResult(), ErrorCode::InteropDeadlineExceeded);
        }

        auto moved = std::move(b);
        Require(bId.IsAlive() && Take(moved.Identity()) == bId, "Moving changed Program identity.");
        auto pending = Take(async.CallAsync({}));
        Require(Take(pending.Poll()) == AsyncPollStatus::Pending, "Operation should suspend.");
        moved = Take(realm.CreateProgram()); // closes original receiving Program
        Require(!bId.IsAlive(), "Destroyed Program identity still live.");
        Deny(link.Call({}), ErrorCode::InteropProgramClosed);
        PollReady(pending);
        Deny(pending.TakeResult(), ErrorCode::InteropProgramClosed);
        Require(Usage(bScope, InteropResources::InboundCalls()) == 0, "Shutdown leaked receiver reservation.");
        Require(Usage(aScope, InteropResources::OutboundCalls()) == 0, "Shutdown leaked caller reservation.");
        Require(Take(realm.DiscoverPrograms()).size() == 2, "Closed Program still discoverable.");
        Require(Take(realm.DiscoverEndpoints()).size() == 1, "Closed endpoint still discoverable.");
        Deny(a.BindEndpoint(bId, ping), ErrorCode::InteropProgramClosed);
        const auto freshId = Take(moved.Identity());
        Require(!(freshId == bId), "Program identity reused after destruction.");
        Take(moved.PublishEndpoint(ping, { aId }, Ping()));
        auto fresh = Take(a.BindEndpoint(freshId, ping));
        auto orphan = Take(fresh.CallAsync({}));
        a = Take(realm.CreateProgram()); // close initiating Program before poll
        Require(!aId.IsAlive(), "Caller did not close.");
        Deny(fresh.Call({}), ErrorCode::InteropProgramClosed);
        PollReady(orphan);
        Deny(orphan.TakeResult(), ErrorCode::InteropProgramClosed);
        Require(Usage(aScope, InteropResources::OutboundCalls()) == 0, "Closed caller leaked accounting.");
    }

    void TestWasmBridge(Runtime& runtime)
    {
        auto realm = Take(runtime.CreateRealm());
        auto client = Take(realm.CreateProgram());
        auto server = Take(realm.CreateProgram());
        auto serverModule = Take(runtime.Compile(nexus::test::WatFileToWasm("server.wat")));
        auto clientModule = Take(runtime.Compile(nexus::test::WatFileToWasm("client.wat")));
        const auto clientId = Take(client.Identity());
        const auto serverId = Take(server.Identity());
        auto wrong = add;
        wrong.parameters[0] = HostValueKind::I64;
        Deny(server.PublishExport(wrong, { clientId }, Take(server.MainDomain().Instantiate(serverModule)), "add"),
            ErrorCode::SignatureMismatch);
        Deny(client.PublishExport(add, { serverId }, Take(server.MainDomain().Instantiate(serverModule)), "add"),
            ErrorCode::InteropCapabilityDenied);
        Take(server.AddModule("server", serverModule));
        Take(server.Instantiate());
        Take(server.PublishExport(add, { clientId }, Take(server.GetInstance("server")), "add"));
        auto inspection = Take(server.GetInstance("server"));
        const EndpointContract mix{ "mix", 1,
            { HostValueKind::I64, HostValueKind::F32, HostValueKind::F64, HostValueKind::I32 }, HostValueKind::F64 };
        Take(server.PublishExport(mix, { clientId }, Take(server.GetInstance("server")), "mix"));
        const auto mixed = Take(client.BindEndpoint(serverId, mix));
        Require(std::get<double>(Take(mixed.Call({ std::int64_t{ 40 }, 0.5F, 0.25, std::int32_t{ 1 } }))) == 41.75,
            "Mixed scalar dispatch failed.");
        const EndpointContract fail{ "fail", 1, {}, HostValueKind::I32 };
        Deny(server.PublishExport(fail, { clientId }, Take(server.GetInstance("server")), "missing"),
            ErrorCode::ExportNotFound);
        Take(server.PublishExport(fail, { clientId }, Take(server.GetInstance("server")), "fail"));
        const auto failure = Take(client.BindEndpoint(serverId, fail));
        Require(!failure.Call({}), "Wasm trap returned success.");
        Require(Usage(Take(server.Services()), InteropResources::InboundCalls()) == 0, "Trap leaked reservation.");
        auto link = Take(client.BindEndpoint(serverId, add));
        Require(std::get<std::int32_t>(Take(link.Call(operands))) == 42, "Synchronous Wasm export failed.");
        Require(Take(inspection.Call<std::int32_t>("count")) == 1, "Server Wasm did not execute.");

        Take(client.DefineInteropImport("math.v1", "add", link));
        Deny(client.MainDomain().Instantiate(clientModule), ErrorCode::StoreRequiresAsync);
        auto opening = Take(client.MainDomain().InstantiateAsync(clientModule));
        PollReady(opening);
        auto guest = Take(opening.TakeInstance());
        auto call = Take(guest.CallAsync<std::int32_t>("run", std::int32_t{ 19 }, std::int32_t{ 23 }));
        PollReady(call);
        Require(Take(call.TakeResult()) == 42, "Guest-to-guest cross-Store call failed.");
        Require(Take(inspection.Call<std::int32_t>("count")) == 2, "Guest call did not execute receiving Wasm.");

        server = Take(realm.CreateProgram());
        auto stale = Take(guest.CallAsync<std::int32_t>("run", std::int32_t{ 19 }, std::int32_t{ 23 }));
        PollReady(stale);
        Require(!stale.TakeResult(), "Stale guest binding unexpectedly executed.");
    }

    void TestNativeAsyncBridge(Runtime& runtime)
    {
        auto realm = Take(runtime.CreateRealm());
        auto client = Take(realm.CreateProgram());
        auto server = Take(realm.CreateProgram());
        const AsyncHostFunctionSignature signature{ add.parameters, { add.result } };
        auto polls = std::make_shared<int>(0);
        Take(server.MainDomain().DefineAsyncFunction("host", "delayed_add", signature,
            [polls](const std::vector<HostValue>& args) -> Result<AsyncHostOperation>
            {
                const auto sum = std::get<std::int32_t>(args[0]) + std::get<std::int32_t>(args[1]);
                auto remaining = std::make_shared<int>(3);
                return AsyncHostOperation{
                    [polls, remaining]() -> Result<AsyncPollStatus>
                    {
                        ++*polls;
                        return --*remaining > 0 ? AsyncPollStatus::Pending : AsyncPollStatus::Ready;
                    },
                    [sum]() -> Result<std::vector<HostValue>> { return std::vector<HostValue>{ sum }; }
                };
            }));
        auto serverModule = Take(runtime.Compile(nexus::test::WatFileToWasm("async_server.wat")));
        auto opening = Take(server.MainDomain().InstantiateAsync(serverModule));
        PollReady(opening);
        Take(server.PublishExport(add, { Take(client.Identity()) }, Take(opening.TakeInstance()), "add"));
        auto link = Take(client.BindEndpoint(Take(server.Identity()), add));
        Take(client.DefineInteropImport("math.v1", "add", link));

        auto clientModule = Take(runtime.Compile(nexus::test::WatFileToWasm("client.wat")));
        auto clientOpening = Take(client.MainDomain().InstantiateAsync(clientModule));
        PollReady(clientOpening);
        auto guest = Take(clientOpening.TakeInstance());
        const auto serverScope = Take(server.Services());
        {
            auto call = Take(guest.CallAsync<std::int32_t>("run", std::int32_t{ 19 }, std::int32_t{ 23 }));
            Require(Take(call.Poll()) == AsyncPollStatus::Pending, "Cross-Store native async did not suspend.");
            // The caller's continuation must own both reservations and the
            // callee's native future until completion or destruction.
            Require(Usage(serverScope, InteropResources::InboundCalls()) == 1, "No live callee reservation.");
        }
        Require(Usage(serverScope, InteropResources::InboundCalls()) == 0, "Dropping caller leaked callee reservation.");
        {
            auto timed = Take(link.CallAsync(operands, std::chrono::steady_clock::now() +
                std::chrono::milliseconds{ 100 }));
            Require(Take(timed.Poll()) == AsyncPollStatus::Pending, "Timed native operation did not suspend.");
            std::this_thread::sleep_for(std::chrono::milliseconds{ 110 });
            PollReady(timed);
            Deny(timed.TakeResult(), ErrorCode::InteropDeadlineExceeded);
            Require(Usage(serverScope, InteropResources::InboundCalls()) == 0, "Deadline leaked callee reservation.");
        }
        auto resumed = Take(guest.CallAsync<std::int32_t>("run", std::int32_t{ 19 }, std::int32_t{ 23 }));
        PollReady(resumed);
        Require(Take(resumed.TakeResult()) == 42, "Native async guest bridge failed.");
        Require(*polls >= 3, "Callee host continuation was not polled.");
        Require(Usage(serverScope, InteropResources::InboundCalls()) == 0, "Native async success leaked reservation.");
    }
}

int main()
{
    try
    {
        auto runtime = Take(nexus::Runtime::Create());
        TestAuthorityAndBudgets(runtime);
        TestResourceAdmission(runtime);
        TestFailureAndLifecycle(runtime);
        TestWasmBridge(runtime);
        TestNativeAsyncBridge(runtime);
        std::cout << "Program interop tests passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
