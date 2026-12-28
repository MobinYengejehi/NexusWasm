#include <nexuswasm/DefaultProviders.hpp>
#include <nexuswasm/FileSystemService.hpp>
#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/OutputService.hpp>

#include "TestWat.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace
{
    using namespace nexus;

    void Require(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    template<typename T>
    T Take(Result<T> result)
    {
        if (!result) throw std::runtime_error(result.GetError().Message());
        return std::move(result).Value();
    }
    void Check(Result<void> result)
    {
        if (!result) throw std::runtime_error(result.GetError().Message());
    }

    template<typename T>
    void ErrorIs(const Result<T>& result, ErrorCode code)
    {
        Require(!result && result.GetError().Code() == code, "Unexpected filesystem error");
    }

    void ProviderTests()
    {
        auto storage = Take(CreateMemoryFileSystem({8, 8, 4}));
        auto root = Take(storage->Root());
        const FileSystemOpenOptions create{true, true, false, false, true, true};
        auto file = Take(storage->Open(root, "first", create));
        Require(Take(storage->Write(file, 0, {1, 2, 3, 4}, false)).count == 4, "Write failed");
        ErrorIs(storage->Open(root, "first", create), ErrorCode::FileSystemAlreadyExists);
        ErrorIs(storage->Open(root, "../escape", create), ErrorCode::FileSystemInvalidPath);
        ErrorIs(storage->Open(root, "C:escape", create), ErrorCode::FileSystemInvalidPath);
        ErrorIs(storage->Open(root, "first/", {}), ErrorCode::FileSystemNotDirectory);
        Check(storage->Rename(root, "first", root, "second"));
        ErrorIs(storage->Open(root, "first", {}), ErrorCode::FileSystemNotFound);
        Require(Take(storage->Stat(file)).size == 4, "Rename invalidated handle");
        Check(storage->Remove(root, "second", false));
        Require(Take(storage->Stat(file)).links == 0, "Unlinked handle lost");
        auto fresh = Take(storage->Open(root, "second", create));
        Require(Take(storage->Stat(fresh)).inode != Take(storage->Stat(file)).inode, "Reused inode");
        Require(Take(storage->Read(file, 0, 4)) == ServicePayload({1, 2, 3, 4}), "Unlinked content lost");
        ErrorIs(storage->Resize(fresh, 5), ErrorCode::FileSystemNoSpace);
        file.reset();
        Check(storage->Resize(fresh, 8));
        ErrorIs(storage->Write(fresh, 8, {1}, false), ErrorCode::FileSystemFileTooLarge);
        Check(storage->Resize(fresh, 0));
        Require(Take(storage->Read(fresh, 0, 8)).empty(), "Truncate did not clear data");
        Check(storage->MakeDirectory(root, "dir"));
        auto dir = Take(storage->Open(root, "dir", {}));
        Check(storage->MakeDirectory(dir, "nested"));
        ErrorIs(storage->MakeDirectory(dir, "too_many"), ErrorCode::FileSystemNoSpace);
        ErrorIs(storage->Remove(root, "dir", true), ErrorCode::FileSystemNotEmpty);
        ErrorIs(storage->Rename(root, "dir", dir, "self"), ErrorCode::FileSystemInvalidPath);
        ErrorIs(storage->Remove(root, "dir", false), ErrorCode::FileSystemIsDirectory);
        auto other = Take(CreateMemoryFileSystem());
        ErrorIs(other->Stat(fresh), ErrorCode::FileSystemBadDescriptor);

        // Relative directory handles must not circumvent absolute depth limits.
        auto deep = Take(CreateMemoryFileSystem());
        auto deepRoot = Take(deep->Root());
        auto cursor = deepRoot;
        for (int i = 0; i < 128; ++i)
        {
            Check(deep->MakeDirectory(cursor, "d"));
            cursor = Take(deep->Open(cursor, "d", {}));
        }
        ErrorIs(deep->MakeDirectory(cursor, "too_deep"), ErrorCode::FileSystemNoSpace);
        Check(deep->MakeDirectory(deepRoot, "extra"));
        ErrorIs(deep->Rename(deepRoot, "extra", cursor, "nested"), ErrorCode::FileSystemNoSpace);
        ErrorIs(deep->Remove(deepRoot, "extra/.", true), ErrorCode::FileSystemInvalidPath);

        // Independent descriptors may append concurrently to one provider.
        auto concurrent = Take(CreateMemoryFileSystem());
        auto r = Take(concurrent->Root());
        auto handle = Take(concurrent->Open(r, "log", create));
        bool ok1 = true, ok2 = true;
        auto append = [&](std::uint8_t marker, bool& ok)
        {
            for (int i = 0; i < 100; ++i)
            {
                auto result = concurrent->Write(handle, 0, {marker, marker}, true);
                if (!result || result.Value().count != 2) { ok = false; return; }
            }
        };
        std::thread a(append, 1, std::ref(ok1));
        std::thread b(append, 2, std::ref(ok2));
        a.join(); b.join();
        auto bytes = Take(concurrent->Read(handle, 0, 400));
        Require(ok1 && ok2 && bytes.size() == 400, "Atomic append lost bytes");
        for (std::size_t i = 0; i < bytes.size(); i += 2)
            Require(bytes[i] == bytes[i + 1], "Append was interleaved");
    }

    ServicePolicy Policy()
    {
        return {FileSystemService::Operations(), 2 * 1024 * 1024, 10000, 1024 * 1024};
    }

    void RequireReleased(const ServiceScope& scope)
    {
        const auto usage = Take(scope.GetResourceUsage(FileSystemService::Descriptors()));
        for (const auto& account : usage.accounts)
            Require(account.usedUnits == 0, "Descriptor quota leaked");
    }

    Module Fixture(Runtime& runtime, const char* name)
    {
        return Take(runtime.Compile(nexus::test::WatFileToWasm(name)));
    }

    void CommandTests()
    {
        auto runtime = Take(Runtime::Create());
        auto root = Take(runtime.Services());
        Check(FileSystemService::Register(root));
        auto realm = Take(runtime.CreateRealm());
        auto program = Take(realm.CreateProgram());
        auto programScope = Take(program.Services());
        auto storage = Take(CreateMemoryFileSystem());
        auto second = Take(CreateMemoryFileSystem());
        WasiCommandOptions options{{{"/data", storage, {true, true, true, true, true, true}},
            {"/other", second, {true, true, true, true, true, true}}}, 3};
        auto preopen = Fixture(runtime, "preopen.wat");
        auto create = Fixture(runtime, "create.wat");
        Require(Take(program.MainDomain().RunWasiCommand(preopen)) == 8, "Unexpected ambient preopen");
        Require(Take(program.MainDomain().RunWasiCommand(preopen, options)) == 76, "Missing root grant ignored");
        RequireReleased(root);
        Check(root.SetCapability(FileSystemService::Id(), Capability::Granted, Policy()));
        Check(root.SetResourceLimit(FileSystemService::Descriptors(), 3));
        Check(programScope.SetResourceLimit(FileSystemService::Descriptors(), 3));
        // Explicit mount validation, including no duplicate virtual names.
        auto bad = options;
        bad.mounts[0].guestPath = "/../data";
        ErrorIs(program.MainDomain().RunWasiCommand(preopen, bad), ErrorCode::FileSystemInvalidConfiguration);
        bad = options;
        bad.mounts[1].guestPath = "/data";
        ErrorIs(program.MainDomain().RunWasiCommand(preopen, bad), ErrorCode::FileSystemInvalidConfiguration);
        bad = options;
        bad.mounts[0].guestPath = "/.";
        ErrorIs(program.MainDomain().RunWasiCommand(preopen, bad), ErrorCode::FileSystemInvalidConfiguration);
        bad = options;
        bad.mounts[0].provider.reset();
        ErrorIs(program.MainDomain().RunWasiCommand(preopen, bad), ErrorCode::FileSystemInvalidConfiguration);

        const auto counts = Take(root.GetResourceAccount(FileSystemService::Id())).usedCalls;
        auto governed = Fixture(runtime, "governance.wat");
        Require(Take(program.MainDomain().RunWasiCommand(governed, options)) == 0, "Governed fixture failed");
        Require(Take(root.GetResourceAccount(FileSystemService::Id())).usedCalls > counts, "No service accounting");
        Require(Take(storage->List(Take(storage->Root()))).empty(), "Invalid path/limit created data");
        RequireReleased(programScope);
        auto trap = Fixture(runtime, "trap.wat");
        Require(!program.MainDomain().RunWasiCommand(trap, options), "Trap was ignored");
        Require(Take(storage->Stat(Take(storage->Open(Take(storage->Root()), "trapfile", {})))).size == 0,
            "Trap fixture never opened file");
        RequireReleased(programScope);

        auto readOnly = options;
        readOnly.mounts[0].rights = {};
        Require(Take(program.MainDomain().RunWasiCommand(create, readOnly)) == 76, "Read-only mount writable");
        auto restricted = Take(realm.CreateProgram());
        auto restrictedScope = Take(restricted.Services());
        Check(restrictedScope.SetCapability(FileSystemService::Id(), Capability::Granted, {{"prestat"}, 128, 10, 128}));
        Require(Take(restricted.MainDomain().RunWasiCommand(preopen, options)) == 0, "Allowed preopen denied");
        Require(Take(restricted.MainDomain().RunWasiCommand(create, options)) == 76, "Operation restriction bypassed");
        auto limited = Take(realm.CreateProgram());
        Check(Take(limited.Services()).SetResourceLimit(FileSystemService::Descriptors(), 1));
        ErrorIs(limited.MainDomain().RunWasiCommand(preopen, options), ErrorCode::ResourceLimitExceeded);
        RequireReleased(root);

        auto budget = Take(realm.CreateProgram());
        Check(Take(budget.Services()).SetCapability(FileSystemService::Id(), Capability::Granted,
            {{"open"}, 128, 10, 3}));
        Require(Take(budget.MainDomain().RunWasiCommand(create, options)) == 76, "Response cap bypassed");
        auto req = Take(realm.CreateProgram());
        Check(Take(req.Services()).SetCapability(FileSystemService::Id(), Capability::Granted,
            {{"open"}, 48, 10, 4}));
        Require(Take(req.MainDomain().RunWasiCommand(create, options)) == 76, "Request cap bypassed");
        ErrorIs(storage->Open(Take(storage->Root()), "created", {}), ErrorCode::FileSystemNotFound);
        auto calls = Take(realm.CreateProgram());
        Check(Take(calls.Services()).SetCapability(FileSystemService::Id(), Capability::Granted,
            {{"prestat"}, 128, 1, 128}));
        Require(Take(calls.MainDomain().RunWasiCommand(preopen, options)) == 0, "Initial call failed");
        Require(Take(calls.MainDomain().RunWasiCommand(preopen, options)) == 76, "Call quota bypassed");
        RequireReleased(root);
    }

    void CompiledGuest(const char* path)
    {
        auto runtime = Take(Runtime::Create());
        auto root = Take(runtime.Services());
        Check(RegisterWasiServices(root));
        Check(FileSystemService::Register(root));
        auto policy = Policy();
        Check(root.SetCapability(FileSystemService::Id(), Capability::Granted, policy));
        (void)Take(DefineDefaultProviders(root));
        Check(root.SetCapability(ArgumentsService::Id(), Capability::Granted, {{"args_sizes_get", "args_get"}}));
        Check(root.SetCapability(EnvironmentService::Id(), Capability::Granted, {{"environ_sizes_get", "environ_get"}}));
        Check(root.SetCapability(OutputService::Id(), Capability::Granted, {{"stdout", "stderr"}}));
        auto realm = Take(runtime.CreateRealm());
        auto program = Take(realm.CreateProgram());
        auto storage = Take(CreateMemoryFileSystem());
        std::ifstream file(path, std::ios::binary);
        Require(static_cast<bool>(file), "Could not load compiled guest");
        std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        auto module = Take(runtime.Compile(bytes));
        auto assets = Take(CreateMemoryFileSystem());
        auto seed = Take(assets->Open(Take(assets->Root()), "seed.txt",
            {true, true, false, false, true, true}));
        Require(Take(assets->Write(seed, 0, {'s', 'e', 'e', 'd'}, false)).count == 4, "Seed failed");
        const auto result = Take(program.MainDomain().RunWasiCommand(module,
            {{{"/data", storage, {true, true, true, true, true, true}},
                {"/assets", assets, {}}}, 16}));
        if (result != 0) throw std::runtime_error("Compiled filesystem guest exit code " + std::to_string(result));
        Require(Take(storage->List(Take(storage->Root()))).empty(), "Compiled guest failed cleanup");
        Require(Take(assets->Read(seed, 0, 4)) == ServicePayload({'s', 'e', 'e', 'd'}),
            "Read-only guest mutated seeded asset");
        RequireReleased(root);
    }
}

int main(int argc, char** argv)
{
    try
    {
        if (argc > 1) CompiledGuest(argv[1]);
        else { ProviderTests(); CommandTests(); }
        std::cout << "Filesystem tests passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
