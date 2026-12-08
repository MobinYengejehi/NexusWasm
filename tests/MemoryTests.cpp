#include <nexuswasm/AsyncCall.hpp>
#include <nexuswasm/AsyncHostFunction.hpp>
#include <nexuswasm/Error.hpp>
#include <nexuswasm/ExecutionDomain.hpp>
#include <nexuswasm/Instance.hpp>
#include <nexuswasm/Module.hpp>
#include <nexuswasm/Program.hpp>
#include <nexuswasm/Realm.hpp>
#include <nexuswasm/Runtime.hpp>

#include "TestWat.hpp"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    using nexus::ErrorCode;
    using I32 = std::int32_t;

    void Require(const bool condition, const char* message)
    {
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }

    template<typename T>
    T Take(nexus::Result<T> result, const char* message)
    {
        if (!result)
        {
            throw std::runtime_error(std::string{ message } + ": " + result.GetError().Message());
        }
        return std::move(result).Value();
    }

    void Check(nexus::Result<void> result, const char* message)
    {
        if (!result)
        {
            throw std::runtime_error(std::string{ message } + ": " + result.GetError().Message());
        }
    }

    template<typename T>
    void ExpectError(const nexus::Result<T>& result, const ErrorCode code, const char* message)
    {
        if (result)
        {
            throw std::runtime_error(std::string{ message } + ": unexpectedly succeeded");
        }
        if (result.GetError().Code() != code)
        {
            throw std::runtime_error(std::string{ message } + ": " + result.GetError().Message());
        }
    }

    nexus::Module Compile(nexus::Runtime& runtime, const std::string_view fixture)
    {
        return Take(runtime.Compile(nexus::test::WatFileToWasm(fixture)), "Compile fixture");
    }

    nexus::Program CreateProgram(nexus::Runtime& runtime)
    {
        auto realm = Take(runtime.CreateRealm(), "Create Realm");
        return Take(realm.CreateProgram(), "Create Program");
    }

    template<typename... Args>
    I32 Call(nexus::Instance& instance, const std::string_view name, Args... args)
    {
        return Take(instance.Call<I32>(name, args...), "Guest call");
    }

    void Add(nexus::Program& program, const std::string_view name, const nexus::Module& module)
    {
        Check(program.AddModule(name, module), "AddModule");
    }

    void VerifyRejectedGraph(
        nexus::Runtime& runtime,
        const nexus::Module& provider,
        const nexus::Module& consumer,
        const ErrorCode error
    )
    {
        auto program = CreateProgram(runtime);
        Add(program, "consumer", consumer);
        Add(program, "mem", provider);
        ExpectError(program.Instantiate(), error, "Invalid memory graph");
        // Preflight must not publish any instance or mark the graph terminal.
        ExpectError(program.GetInstance("mem"), ErrorCode::ModuleGraphNotInstantiated,
            "Invalid graph exposed provider");
        ExpectError(program.Instantiate(), error, "Preflight retry changed error");
    }

    void TestIsolation(nexus::Runtime& runtime, const nexus::Module& provider)
    {
        auto program = CreateProgram(runtime);
        Add(program, "a", provider);
        Add(program, "b", provider);
        Check(program.Instantiate(), "Isolated graph");
        auto a = Take(program.GetInstance("a"), "Get a");
        auto b = Take(program.GetInstance("b"), "Get b");
        Require(Call(a, "write", I32{ 16 }, I32{ 1234 }) == 1234, "Write a");
        Require(Call(b, "read", I32{ 16 }) == 0, "Independent memory aliased");
        Require(Call(a, "grow", I32{ 1 }) == 2, "Grow a");
        Require(Call(b, "size") == 2, "Independent size changed");
    }

    void TestSharedAddressSpace(
        nexus::Runtime& runtime,
        const nexus::Module& provider,
        const nexus::Module& consumer
    )
    {
        auto program = CreateProgram(runtime);
        // Reverse registration order: both consumers require the provider.
        Add(program, "first", consumer);
        Add(program, "second", consumer);
        Add(program, "mem", provider);
        Check(program.Instantiate(), "Shared address-space graph");
        auto owner = Take(program.GetInstance("mem"), "Get memory provider");
        auto first = Take(program.GetInstance("first"), "Get first consumer");
        auto second = Take(program.GetInstance("second"), "Get second consumer");

        Require(Call(owner, "write", I32{ 32 }, I32{ 111 }) == 111, "Provider write");
        Require(Call(first, "read", I32{ 32 }) == 111, "Consumer did not see provider write");
        Require(Call(first, "write", I32{ 32 }, I32{ 222 }) == 222, "Consumer write");
        Require(Call(owner, "read", I32{ 32 }) == 222, "Provider did not see consumer write");
        Require(Call(second, "read", I32{ 32 }) == 222, "Second consumer did not see write");
        Require(Call(second, "bias", I32{ 41 }) == 42, "Function import regression");

        Require(Call(first, "grow", I32{ 1 }) == 2, "Grow imported memory");
        Require(Call(owner, "size") == 3 && Call(second, "size") == 3, "Growth not aliased");
        Require(Call(second, "read", I32{ 131072 }) == 0, "New page not zeroed");
        Require(Call(second, "write", I32{ 131072 }, I32{ 333 }) == 333, "Write new page");
        Require(Call(owner, "read", I32{ 131072 }) == 333, "New page not aliased");
        Require(Call(first, "grow", I32{ 2 }) == -1, "Growth exceeded provider maximum");
        Require(Call(owner, "size") == 3, "Failed growth changed memory size");
        ExpectError(first.Call<I32>("read", I32{ 196608 }), ErrorCode::Trap, "Out-of-bounds load");
        Require(Call(first, "read", I32{ 32 }) == 222, "Memory unusable after trap");

        // The same compiled modules in another Program have a different Store.
        auto other = CreateProgram(runtime);
        Add(other, "mem", provider);
        Add(other, "first", consumer);
        Check(other.Instantiate(), "Second Program");
        auto otherConsumer = Take(other.GetInstance("first"), "Get other consumer");
        Require(Call(otherConsumer, "read", I32{ 32 }) == 0, "Cross-Store memory alias");
        Require(Call(otherConsumer, "size") == 2, "Cross-Store growth leak");

        // An outstanding native future exclusively owns the Store.
        {
            auto future = Take(first.CallAsync<I32>("read", I32{ 32 }), "Async memory read");
            ExpectError(owner.Call<I32>("grow", I32{ 1 }), ErrorCode::StoreBusy,
                "Memory growth bypassed Store guard");
            ExpectError(second.CallAsync<I32>("read", I32{ 32 }), ErrorCode::StoreBusy,
                "Second async call bypassed Store guard");
            Require(Call(otherConsumer, "read", I32{ 32 }) == 0, "Other Store blocked");
            bool ready = false;
            for (std::size_t i = 0; i < 64; ++i)
            {
                if (Take(future.Poll(), "Poll") == nexus::AsyncPollStatus::Ready)
                {
                    ready = true;
                    break;
                }
            }
            Require(ready, "Memory call did not complete");
            Require(Take(future.TakeResult(), "Async result") == 222, "Async memory result");
        }
        Require(Call(owner, "size") == 3, "Store did not recover after async completion");
        {
            auto future = Take(first.CallAsync<I32>("read", I32{ 32 }), "Cancellable read");
            ExpectError(owner.Call<I32>("size"), ErrorCode::StoreBusy, "Cancelled future guard");
        }
        Require(Call(owner, "read", I32{ 32 }) == 222, "Store did not recover after cancellation");

        // A moved-from instance and a moved-from Program must fail safely.
        auto moved = std::move(first);
        ExpectError(first.Call<I32>("size"), ErrorCode::InvalidState, "Moved-from Instance");
        auto movedProgram = std::move(program);
        ExpectError(program.GetInstance("mem"), ErrorCode::InvalidState, "Moved-from Program");
        Require(Call(moved, "read", I32{ 32 }) == 222, "Program move lost memory");
        auto movedOwner = Take(movedProgram.GetInstance("mem"), "Moved Program instance");
        Require(Call(movedOwner, "size") == 3, "Moved Program lookup failed");
    }

    void TestFailures(nexus::Runtime& runtime, const nexus::Module& provider, const nexus::Module& consumer)
    {
        // Missing provider: retry succeeds after adding the dependency.
        auto retry = CreateProgram(runtime);
        Add(retry, "consumer", consumer);
        ExpectError(retry.Instantiate(), ErrorCode::UnresolvedImport, "Missing namespace");
        Add(retry, "mem", provider);
        ExpectError(retry.AddModule("mem", provider), ErrorCode::DuplicateModuleNamespace, "Duplicate namespace");
        Check(retry.Instantiate(), "Retry after provider added");

        // An unbounded import accepts a bounded or unbounded provider.
        const auto unboundedConsumer = Compile(runtime, "unbounded_consumer.wat");
        auto unboundedImport = CreateProgram(runtime);
        Add(unboundedImport, "mem", provider);
        Add(unboundedImport, "consumer", unboundedConsumer);
        Check(unboundedImport.Instantiate(), "Unbounded consumer with bounded provider");
        auto unboundedBoth = CreateProgram(runtime);
        Add(unboundedBoth, "mem", Compile(runtime, "unbounded.wat"));
        Add(unboundedBoth, "consumer", unboundedConsumer);
        Check(unboundedBoth.Instantiate(), "Unbounded consumer with unbounded provider");

        // A consumer's initialization must operate on the provider's memory.
        auto initialized = CreateProgram(runtime);
        Add(initialized, "consumer", Compile(runtime, "initialize_memory.wat"));
        Add(initialized, "mem", provider);
        Check(initialized.Instantiate(), "Imported-memory initialization");
        auto initializedOwner = Take(initialized.GetInstance("mem"), "Get initialized provider");
        Require(Call(initializedOwner, "read", I32{ 64 }) == 77, "Start function did not update provider memory");
        Require(Call(initializedOwner, "read", I32{ 68 }) == 42, "Data segment did not update provider memory");

        VerifyRejectedGraph(runtime, provider, Compile(runtime, "missing_export.wat"), ErrorCode::MissingDependencyExport);
        VerifyRejectedGraph(runtime, provider, Compile(runtime, "wrong_kind.wat"), ErrorCode::ImportKindMismatch);
        VerifyRejectedGraph(runtime, provider, Compile(runtime, "minimum_mismatch.wat"), ErrorCode::ImportMemoryTypeMismatch);
        VerifyRejectedGraph(runtime, provider, Compile(runtime, "maximum_mismatch.wat"), ErrorCode::ImportMemoryTypeMismatch);
        VerifyRejectedGraph(runtime, Compile(runtime, "unbounded.wat"), consumer, ErrorCode::ImportMemoryTypeMismatch);
        VerifyRejectedGraph(runtime, provider, Compile(runtime, "global_import.wat"), ErrorCode::UnsupportedDirectImportKind);

        // If a proposal is disabled by the pinned engine, compilation is itself
        // the rejection boundary. Otherwise the direct-link preflight rejects it.
        for (const auto* name : { "memory64_import.wat", "shared_import.wat", "multi_import.wat" })
        {
            auto compiled = runtime.Compile(nexus::test::WatFileToWasm(name));
            if (compiled)
            {
                VerifyRejectedGraph(runtime, provider, compiled.Value(), ErrorCode::UnsupportedMemoryType);
            }
            else
            {
                ExpectError(compiled, ErrorCode::CompilationFailed, "Unsupported feature compilation");
            }
        }

        auto cycle = CreateProgram(runtime);
        Add(cycle, "a", Compile(runtime, "cycle_a.wat"));
        Add(cycle, "b", Compile(runtime, "cycle_b.wat"));
        ExpectError(cycle.Instantiate(), ErrorCode::CyclicModuleDependency, "Memory cycle");

        // A start trap occurs after mutation begins: no retry or instance access.
        auto terminal = CreateProgram(runtime);
        Add(terminal, "mem", provider);
        Add(terminal, "consumer", Compile(runtime, "start_trap.wat"));
        ExpectError(terminal.Instantiate(), ErrorCode::Trap, "Consumer start trap");
        ExpectError(terminal.Instantiate(), ErrorCode::ModuleGraphFailed, "Terminal graph retry");
        ExpectError(terminal.GetInstance("mem"), ErrorCode::ModuleGraphNotInstantiated, "Failed graph instance");

        auto foreignRuntime = Take(nexus::Runtime::Create(), "Foreign Runtime");
        auto foreign = CreateProgram(foreignRuntime);
        ExpectError(foreign.AddModule("mem", provider), ErrorCode::RuntimeMismatch, "Cross-runtime module");

        // No conflicting publication over an existing host binding.
        auto collision = CreateProgram(runtime);
        nexus::AsyncHostFunctionSignature signature;
        signature.results = { nexus::HostValueKind::I32 };
        Check(collision.MainDomain().DefineAsyncFunction("mem", "memory", signature,
            [](const std::vector<nexus::HostValue>&) -> nexus::Result<nexus::AsyncHostOperation>
            {
                return nexus::AsyncHostOperation{
                    []() -> nexus::Result<nexus::AsyncPollStatus> { return nexus::AsyncPollStatus::Ready; },
                    []() -> nexus::Result<std::vector<nexus::HostValue>> { return std::vector<nexus::HostValue>{ I32{ 0 } }; }
                };
            }), "Define colliding host binding");
        Add(collision, "mem", provider);
        ExpectError(collision.Instantiate(), ErrorCode::LinkerDefinitionFailed, "Ambiguous memory binding");
        ExpectError(collision.Instantiate(), ErrorCode::LinkerDefinitionFailed, "Collision preflight retry");
    }

    void TestActivationGuard(nexus::Runtime& runtime, const nexus::Module& provider, const nexus::Module& consumer)
    {
        auto program = CreateProgram(runtime);
        auto standalone = Take(program.MainDomain().Instantiate(provider), "Standalone provider");
        Add(program, "mem", provider);
        Add(program, "consumer", consumer);
        {
            auto future = Take(standalone.CallAsync<I32>("size"), "Active future");
            ExpectError(program.Instantiate(), ErrorCode::StoreBusy, "Graph activation during async");
            ExpectError(program.MainDomain().Instantiate(provider), ErrorCode::StoreBusy, "Sync instantiate during async");
        }
        Check(program.Instantiate(), "Graph activation after cancellation");
        auto linked = Take(program.GetInstance("consumer"), "Get linked consumer");
        Require(Call(linked, "size") == 2, "Memory graph failed after cancellation");
    }

    nexus::Instance DetachedInstance(nexus::Runtime& runtime, const nexus::Module& provider)
    {
        auto program = CreateProgram(runtime);
        Add(program, "mem", provider);
        Check(program.Instantiate(), "Lifetime graph");
        return Take(program.GetInstance("mem"), "Lifetime instance");
    }
}

int main()
{
    try
    {
        auto runtime = Take(nexus::Runtime::Create(), "Create Runtime");
        const auto provider = Compile(runtime, "provider.wat");
        const auto consumer = Compile(runtime, "consumer.wat");
        TestIsolation(runtime, provider);
        TestSharedAddressSpace(runtime, provider, consumer);
        TestFailures(runtime, provider, consumer);
        TestActivationGuard(runtime, provider, consumer);
        auto detached = DetachedInstance(runtime, provider);
        ExpectError(detached.Call<I32>("size"), ErrorCode::InvalidState, "Destroyed Store");
        std::cout << "NexusWasm standard memory linking OK\n";
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "FAILED: " << exception.what() << '\n';
        return 1;
    }
}
