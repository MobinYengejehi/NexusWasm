#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/Realm.hpp>
#include <nexuswasm/Program.hpp>
#include <nexuswasm/InlineWasm.hpp>

#include <wasmtime.h>

#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using I32 = std::int32_t;
    using nexus::ErrorCode;

    void Require(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    template<typename T>
    T Take(nexus::Result<T> result)
    {
        if (!result) throw std::runtime_error(result.GetError().Message());
        return std::move(result).Value();
    }

    void Check(nexus::Result<void> result)
    {
        if (!result) throw std::runtime_error(result.GetError().Message());
    }

    template<typename T>
    void Denied(const nexus::Result<T>& result)
    {
        Require(!result, "Operation unexpectedly succeeded");
    }

    nexus::Module Compile(nexus::Runtime& runtime, const std::string& wat)
    {
        wasm_byte_vec_t bytes{};
        if (auto* error = wasmtime_wat2wasm(wat.data(), wat.size(), &bytes))
        {
            wasm_name_t message{};
            wasmtime_error_message(error, &message);
            std::string text{message.data, message.size};
            wasm_name_delete(&message);
            wasmtime_error_delete(error);
            throw std::runtime_error(text);
        }
        auto result = runtime.Compile(reinterpret_cast<const std::uint8_t*>(bytes.data), bytes.size);
        wasm_byte_vec_delete(&bytes);
        return Take(std::move(result));
    }

    nexus::Module Guest(nexus::Runtime& runtime, const std::string& body,
                        const std::string& table = "(table (export \"__indirect_function_table\") 1 funcref)",
                        const std::string& signature = "i:ii")
    {
        return Compile(runtime, R"(
            (module
              (type $binary (func (param i32 i32) (result i32)))
              (import "nexus.inline.v1" "resolve" (func $resolve (param i32 i32 i32 i32) (result i32)))
              (memory (export "memory") 1)
        )" + table + R"(
              (global $slot (mut i32) (i32.const 0))
              (data (i32.const 0) ")" + signature + R"(")
              (data (i32.const 32) ")" + body + R"(")
              (func (export "resolve") (result i32)
                i32.const 0 i32.const )" + std::to_string(signature.size()) +
                " i32.const 32 i32.const " + std::to_string(body.size()) + R"(
                call $resolve global.set $slot global.get $slot)
              (func (export "call") (param i32 i32) (result i32)
                local.get 0 local.get 1 global.get $slot call_indirect (type $binary))
              (func (export "bad_pointer") (result i32)
                i32.const -1 i32.const 4 i32.const 32 i32.const 1 call $resolve)
              (func (export "bad_length") (result i32)
                i32.const 0 i32.const 9999 i32.const 32 i32.const 1 call $resolve)
              (func (export "clear") (result i32)
                global.get $slot ref.null func table.set i32.const 0)
            )
        )");
    }

    void Test()
    {
        auto runtime = Take(nexus::Runtime::Create());
        auto realm = Take(runtime.CreateRealm());
        auto program = Take(realm.CreateProgram());
        auto& domain = program.MainDomain();
        const std::string add = "local.get 0 local.get 1 i32.add";
        auto module = Guest(runtime, add);
        Denied(domain.Instantiate(module));
        Denied(domain.DefineInlineWasm({"i:ii", add, {}}));
        Check(domain.EnableInlineWasm({8, 3}));
        Denied(domain.EnableInlineWasm());
        Denied(domain.DefineInlineWasm({"bad", add, {}}));
        Check(domain.DefineInlineWasm({"i:ii", add, {}}));
        Denied(domain.DefineInlineWasm({"i:ii", add, {}}));
        Require(Take(domain.GetInlineWasmStatistics()).compilations == 0, "Not lazy");
        auto guest = Take(domain.Instantiate(module));
        auto first = Take(guest.Call<I32>("resolve"));
        Require(first == 1, "Slot must follow null slot");
        Require(Take(guest.Call<I32>("resolve")) == first, "Same-table cache miss");
        for (I32 i = 0; i < 100; ++i)
            Require(Take(guest.Call<I32>("call", i, I32{42})) == i + 42, "Wrong indirect result");
        auto stats = Take(domain.GetInlineWasmStatistics());
        Require(stats.resolutions == 2 && stats.compilations == 1 && stats.instantiations == 1 &&
                stats.tableInstallations == 1 && stats.tableCacheHits == 1, "Hot path touched resolver/cache");
        Denied(guest.Call<I32>("bad_pointer"));
        Denied(guest.Call<I32>("bad_length"));

        auto other = Take(domain.Instantiate(module));
        Require(Take(other.Call<I32>("resolve")) == 1 &&
            Take(other.Call<I32>("call", I32{20}, I32{22})) == 42, "Independent table failed");
        stats = Take(domain.GetInlineWasmStatistics());
        Require(stats.instantiations == 1 && stats.tableInstallations == 2, "Store instance not reused");
        Take(guest.Call<I32>("clear"));
        Require(Take(guest.Call<I32>("resolve")) == 2, "Cleared slot was reused");
        auto third = Take(domain.Instantiate(module));
        Denied(third.Call<I32>("resolve"));
        Require(Take(other.Call<I32>("call", I32{3}, I32{4})) == 7, "Existing slot broken after quota denial");
        auto unauthorized = Take(domain.Instantiate(Guest(runtime, "i32.const 99")));
        Denied(unauthorized.Call<I32>("resolve"));
        auto wrongSignature = Take(domain.Instantiate(Guest(runtime, add,
            "(table (export \"__indirect_function_table\") 1 funcref)", "I:ii")));
        Denied(wrongSignature.Call<I32>("resolve"));

        auto secondProgram = Take(realm.CreateProgram());
        auto& second = secondProgram.MainDomain();
        Check(second.EnableInlineWasm());
        Check(second.DefineInlineWasm({"i:ii", add, {}}));
        auto secondGuest = Take(second.Instantiate(module));
        Take(secondGuest.Call<I32>("resolve"));
        stats = Take(second.GetInlineWasmStatistics());
        Require(stats.compilations == 0 && stats.compiledCacheHits == 1 &&
            stats.instantiations == 1, "Runtime compiled cache failed");
        auto frozen = Take(second.Instantiate(Guest(runtime, add,
            "(table (export \"__indirect_function_table\") 1 1 funcref)")));
        Denied(frozen.Call<I32>("resolve"));
        auto noExport = Take(second.Instantiate(Guest(runtime, add, "(table 1 funcref)")));
        Denied(noExport.Call<I32>("resolve"));
        auto wrongTable = Take(second.Instantiate(Compile(runtime, R"(
            (module
              (import "nexus.inline.v1" "resolve" (func $resolve (param i32 i32 i32 i32) (result i32)))
              (memory (export "memory") 1)
              (table (export "__indirect_function_table") 1 externref)
              (data (i32.const 0) "i:ii")
              (data (i32.const 32) "local.get 0 local.get 1 i32.add")
              (func (export "resolve") (result i32)
                i32.const 0 i32.const 4 i32.const 32 i32.const 31 call $resolve))
        )")));
        Denied(wrongTable.Call<I32>("resolve"));
        Check(second.DefineInlineWasm({"i:ii", "i64.const 7", {}}));
        auto invalid = Take(second.Instantiate(Guest(runtime, "i64.const 7")));
        Denied(invalid.Call<I32>("resolve"));
        Denied(invalid.Call<I32>("resolve"));

        // Explicit same-Store multi-memory access, no implicit caller memory.
        auto memoryModule = Compile(runtime, R"((module
          (memory (export "one") 1)
          (memory (export "two") 1)
          (data (memory 0) (i32.const 0) "\14\00\00\00")
          (data (memory 1) (i32.const 0) "\16\00\00\00")
        ))");
        auto memory = Take(second.Instantiate(memoryModule));
        auto otherMemory = Take(domain.Instantiate(memoryModule));
        const std::string load = "local.get 0 i32.load $m0 local.get 1 i32.load $m1 i32.add";
        Denied(second.DefineInlineWasm({"i:ii", load, {{&otherMemory, "one"}, {&memory, "two"}}}));
        Denied(second.DefineInlineWasm({"i:ii", load, {{&memory, "absent"}}}));
        Check(second.DefineInlineWasm({"i:ii", load, {{&memory, "one"}, {&memory, "two"}}}));
        auto multi = Take(second.Instantiate(Guest(runtime, load)));
        Take(multi.Call<I32>("resolve"));
        Require(Take(multi.Call<I32>("call", I32{0}, I32{0})) == 42, "Multi-memory result wrong");
        Denied(multi.Call<I32>("call", I32{-1}, I32{0}));

        // Async cold resolution is denied instead of attempting nested sync
        // instantiation inside a native Wasmtime async future.
        auto fresh = Take(second.Instantiate(module));
        auto async = Take(fresh.CallAsync<I32>("resolve"));
        while (Take(async.Poll()) != nexus::AsyncPollStatus::Ready) {}
        Denied(async.TakeResult());
        auto hot = Take(secondGuest.CallAsync<I32>("call", I32{20}, I32{22}));
        while (Take(hot.Poll()) != nexus::AsyncPollStatus::Ready) {}
        Require(Take(hot.TakeResult()) == 42, "Resolved guest call failed under native async");

        // The Module Graph resolves the registered frontend without turning
        // every ordinary inline guest into an async module.
        auto graph = Take(realm.CreateProgram());
        Check(graph.MainDomain().EnableInlineWasm());
        Check(graph.MainDomain().DefineInlineWasm({"i:ii", add, {}}));
        Check(graph.AddModule("guest", module));
        Check(graph.Instantiate());
        auto graphGuest = Take(graph.GetInstance("guest"));
        Take(graphGuest.Call<I32>("resolve"));
        Require(Take(graphGuest.Call<I32>("call", I32{20}, I32{22})) == 42, "Inline Module Graph failed");

        // A body cannot escape the generated function to install a start.
        const std::string injected = "i32.const 0) (start 0) (func";
        Check(second.DefineInlineWasm({"i:ii", injected, {}}));
        auto badModule = Take(second.Instantiate(Guest(runtime, injected)));
        Denied(badModule.Call<I32>("resolve"));
        // Even trusted malformed definitions cannot change the call signature.
        const std::string extraParam = "(param i32) i32.const 0";
        Check(second.DefineInlineWasm({"i:ii", extraParam, {}}));
        auto badSignature = Take(second.Instantiate(Guest(runtime, extraParam)));
        Denied(badSignature.Call<I32>("resolve"));

        // An ancestor limit governs multiple sibling Programs. Leases live
        // until Store teardown, not the destruction of an Instance wrapper.
        auto governedRealm = Take(runtime.CreateRealm());
        auto scope = Take(governedRealm.Services());
        Check(scope.SetResourceLimit(nexus::InlineWasmResources::Definitions(), 2));
        Check(scope.SetResourceLimit(nexus::InlineWasmResources::TableSlots(), 1));
        auto available = [&](const nexus::ResourceId& resource) {
            return Take(scope.GetResourceUsage(resource)).availableUnits;
        };
        {
            auto a = Take(governedRealm.CreateProgram());
            auto b = Take(governedRealm.CreateProgram());
            Check(a.MainDomain().EnableInlineWasm());
            Check(b.MainDomain().EnableInlineWasm());
            Check(a.MainDomain().DefineInlineWasm({"i:ii", add, {}}));
            Check(b.MainDomain().DefineInlineWasm({"i:ii", add, {}}));
            Denied(b.MainDomain().DefineInlineWasm({"i:ii", "i32.const 1", {}}));
            Require(available(nexus::InlineWasmResources::Definitions()) == 0, "Definition reservation missing");
            {
                auto i = Take(a.MainDomain().Instantiate(module));
                Take(i.Call<I32>("resolve"));
            }
            auto i = Take(b.MainDomain().Instantiate(module));
            Denied(i.Call<I32>("resolve"));
            Require(available(nexus::InlineWasmResources::TableSlots()) == 0, "Table lease prematurely released");
        }
        Require(available(nexus::InlineWasmResources::Definitions()) == 2 &&
            available(nexus::InlineWasmResources::TableSlots()) == 1, "Store teardown leaked reservations");
    }

    void ParallelStores()
    {
        auto runtime = Take(nexus::Runtime::Create());
        auto realm = Take(runtime.CreateRealm());
        auto a = Take(realm.CreateProgram());
        auto b = Take(realm.CreateProgram());
        const std::string body = "local.get 0 local.get 1 i32.add";
        auto module = Guest(runtime, body);
        Check(a.MainDomain().EnableInlineWasm());
        Check(b.MainDomain().EnableInlineWasm());
        Check(a.MainDomain().DefineInlineWasm({"i:ii", body, {}}));
        Check(b.MainDomain().DefineInlineWasm({"i:ii", body, {}}));
        auto first = Take(a.MainDomain().Instantiate(module));
        auto second = Take(b.MainDomain().Instantiate(module));
        std::exception_ptr firstError, secondError;
        auto execute = [](nexus::Instance& instance, std::exception_ptr& error) {
            try
            {
                Take(instance.Call<I32>("resolve"));
                Require(Take(instance.Call<I32>("call", I32{20}, I32{22})) == 42,
                    "Concurrent independent Store execution failed");
            }
            catch (...)
            {
                error = std::current_exception();
            }
        };
        // Transfer each independent Store to one native owner; no concurrent
        // access to one Store is allowed by the current runtime contract.
        std::thread worker([&] { execute(first, firstError); });
        execute(second, secondError);
        worker.join();
        if (firstError) std::rethrow_exception(firstError);
        if (secondError) std::rethrow_exception(secondError);
        const auto one = Take(a.MainDomain().GetInlineWasmStatistics());
        const auto two = Take(b.MainDomain().GetInlineWasmStatistics());
        Require(one.compilations + two.compilations == 1 &&
            one.compiledCacheHits + two.compiledCacheHits == 1 &&
            one.instantiations == 1 && two.instantiations == 1,
            "Engine cache did not coordinate independent Stores");

        // A separate Runtime must compile its own auxiliary module.
        auto independent = Take(nexus::Runtime::Create());
        auto independentRealm = Take(independent.CreateRealm());
        auto independentProgram = Take(independentRealm.CreateProgram());
        auto independentModule = Guest(independent, body);
        Check(independentProgram.MainDomain().EnableInlineWasm());
        Check(independentProgram.MainDomain().DefineInlineWasm({"i:ii", body, {}}));
        auto guest = Take(independentProgram.MainDomain().Instantiate(independentModule));
        Take(guest.Call<I32>("resolve"));
        auto stats = Take(independentProgram.MainDomain().GetInlineWasmStatistics());
        Require(stats.compilations == 1 && stats.compiledCacheHits == 0,
            "Compiled cache crossed Runtime engines");
    }

    void ToolchainGuest(const char* path)
    {
        std::ifstream file{path, std::ios::binary};
        Require(static_cast<bool>(file), "Could not read guest binary");
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>{file}), {});
        auto runtime = Take(nexus::Runtime::Create());
        auto realm = Take(runtime.CreateRealm());
        auto program = Take(realm.CreateProgram());
        auto& domain = program.MainDomain();
        Check(domain.EnableInlineWasm());
        Check(domain.DefineInlineWasm({"i:ii", "local.get 0 local.get 1 i32.add", {}}));
        Check(domain.DefineInlineWasm({"F:F", "local.get 0 f64.const 2 f64.mul", {}}));
        Check(domain.DefineInlineWasm({"I:I", "local.get 0 i64.const 1 i64.add", {}}));
        Check(domain.DefineInlineWasm({"v:i", "local.get 0 drop", {}}));
        Check(domain.DefineInlineWasm({"f:f", "local.get 0 f32.const 0.5 f32.mul", {}}));
        auto guest = Take(domain.Instantiate(Take(runtime.Compile(bytes))));
        Check(domain.DefineInlineWasm({"i:i", "local.get 0 i32.load $m0", {{&guest, "memory"}}}));
        Require(Take(guest.Call<I32>("run")) == 42, "Compiled guest failed");
        auto stats = Take(domain.GetInlineWasmStatistics());
        Require(stats.resolutions == 6 && stats.tableInstallations == 6, "Compiled guest hot calls failed");
    }
}

int main(int argc, char** argv)
{
    try
    {
        if (argc == 2) ToolchainGuest(argv[1]);
        else
        {
            Test();
            ParallelStores();
        }
        std::cout << "Inline Wasm tests passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
