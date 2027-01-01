#include <nexuswasm/DefaultProviders.hpp>
#include <nexuswasm/NativeFileSystem.hpp>
#include <nexuswasm/OutputService.hpp>
#include <nexuswasm/Runtime.hpp>

#include "TestWat.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>
#if defined(__linux__)
#include <sys/stat.h>
#endif

namespace
{
    using namespace nexus;
    namespace fs = std::filesystem;
    constexpr FileSystemMountRights Full{true, true, true, true, true, true};
    constexpr FileSystemOpenOptions Create{true, true, false, false, true, true};
    constexpr FileSystemOpenOptions Read{false, false, false, false, true, false};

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
        if (result || result.GetError().Code() != code)
            throw std::runtime_error(result ? "Unexpected success" : result.GetError().Message());
    }

    struct TempDirectory final
    {
        fs::path path;
        TempDirectory()
        {
            const auto time = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto base = fs::temp_directory_path();
            for (unsigned i = 0; i < 128; ++i)
            {
                auto candidate = base / ("nexuswasm-native-" + std::to_string(time) + "-" + std::to_string(i));
                if (fs::create_directory(candidate)) { path = std::move(candidate); return; }
            }
            throw std::runtime_error("Could not create temporary directory");
        }
        ~TempDirectory() { std::error_code error; fs::remove_all(path, error); }
    };

    std::string DiskRead(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        Require(static_cast<bool>(input), "Could not read real disk file");
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    [[maybe_unused]] void NativeTests()
    {
        TempDirectory temp;
        const auto data = temp.path / "data";
        const auto outside = temp.path / "outside";
        fs::create_directory(data);
        fs::create_directory(outside);
        { std::ofstream out(outside / "secret.txt"); out << "SAFE"; }
        ErrorIs(NativeFileSystem::Create("relative"), ErrorCode::FileSystemInvalidConfiguration);
        ErrorIs(NativeFileSystem::Create(data, {0, 3}), ErrorCode::FileSystemInvalidConfiguration);
        auto provider = Take(NativeFileSystem::Create(data, {1024, 8}));
        auto root = Take(provider->Root());
        auto other = Take(NativeFileSystem::Create(outside));
        auto otherRoot = Take(other->Root());
        ErrorIs(provider->Stat(otherRoot), ErrorCode::FileSystemBadDescriptor);
        ErrorIs(provider->Open(otherRoot, "secret.txt", Read), ErrorCode::FileSystemBadDescriptor);
        ErrorIs(provider->Open(root, "../outside/secret.txt", Read), ErrorCode::FileSystemInvalidPath);
        ErrorIs(provider->Open(root, "C:secret", Read), ErrorCode::FileSystemInvalidPath);
        ErrorIs(provider->Open(root, "/secret.txt", Read), ErrorCode::FileSystemInvalidPath);
        ErrorIs(provider->Open(root, "a\\b", Read), ErrorCode::FileSystemInvalidPath);

        Check(provider->MakeDirectory(root, "sub"));
        auto dir = Take(provider->Open(root, "sub", {false,false,false,true,false,false}));
        auto file = Take(provider->Open(dir, "test.txt", Create));
        Require(Take(provider->Write(file, 0, {'h','i'}, false)).count == 2, "Native write failed");
        Check(provider->Sync(file, false));
        Require(DiskRead(data / "sub" / "test.txt") == "hi", "No real disk persistence");
        const auto info = Take(provider->Stat(file));
        Require(info.kind == FileSystemNodeKind::RegularFile && info.size == 2 &&
            info.modificationTimeNs != 0 && info.changeTimeNs != 0, "Invalid native metadata");
        ErrorIs(provider->Open(dir, "test.txt", Create), ErrorCode::FileSystemAlreadyExists);
        ErrorIs(provider->Open(dir, "test.txt/", Read), ErrorCode::FileSystemNotDirectory);
        ErrorIs(provider->Write(file, 1024, {1}, false), ErrorCode::FileSystemFileTooLarge);
        ErrorIs(provider->Resize(file, 1025), ErrorCode::FileSystemFileTooLarge);
        auto onlyRead = Take(provider->Open(dir, "test.txt", Read));
        ErrorIs(provider->Write(onlyRead, 0, {1}, false), ErrorCode::ServiceCapabilityDenied);
        ErrorIs(provider->Resize(onlyRead, 0), ErrorCode::ServiceCapabilityDenied);
        auto metadata = Take(provider->Open(dir, "test.txt", {}));
        ErrorIs(provider->Read(metadata, 0, 1), ErrorCode::ServiceCapabilityDenied);
        Check(provider->Resize(file, 4));
        Require(Take(provider->Read(file, 0, 4)) == ServicePayload({'h','i',0,0}), "Resize lost bytes");
        Check(provider->Rename(dir, "test.txt", root, "renamed.txt"));
        Require(Take(provider->Stat(file)).inode == info.inode, "Rename retargeted open handle");
        Require(Take(provider->Read(onlyRead, 0, 2)) == ServicePayload({'h','i'}), "Read handle lost");
        Require(!fs::exists(data / "sub" / "test.txt"), "Old filename still exists");
        Require(Take(provider->List(root)).size() == 2, "Native list failed");
        Check(provider->Remove(root, "renamed.txt", false));
        Require(!fs::exists(data / "renamed.txt"), "Unlink failed");
        Require(Take(provider->Read(file, 0, 2)) == ServicePayload({'h','i'}), "Unlink retargeted open handle");
        file.reset(); onlyRead.reset(); metadata.reset(); dir.reset();
        Check(provider->Remove(root, "sub", true));
        Require(Take(provider->List(root)).empty(), "Native cleanup failed");

        // A separate provider instance points to the same physical tree.
        auto second = Take(NativeFileSystem::Create(data, {1024, 8}));
        auto log = Take(provider->Open(root, "log", Create));
        auto log2 = Take(second->Open(Take(second->Root()), "log", {false,false,false,false,true,true}));
        bool good1 = true, good2 = true;
        auto append = [&](const std::shared_ptr<NativeFileSystem>& fsProvider,
            const FileSystemNodePtr& handle, std::uint8_t marker, bool& good)
        {
            for (int i = 0; i < 100; ++i)
            {
                auto result = fsProvider->Write(handle, 0, {marker, marker}, true);
                if (!result || result.Value().count != 2) { good = false; return; }
            }
        };
        std::thread a(append, std::cref(provider), std::cref(log), 1, std::ref(good1));
        std::thread b(append, std::cref(second), std::cref(log2), 2, std::ref(good2));
        a.join(); b.join();
        auto bytes = Take(provider->Read(log, 0, 400));
        Require(good1 && good2 && bytes.size() == 400, "Native append lost bytes");
        for (std::size_t i = 0; i < bytes.size(); i += 2)
            Require(bytes[i] == bytes[i+1], "Native append interleaved");
        log.reset(); log2.reset();
        Check(provider->Remove(root, "log", false));

        // Hard links, symlinks/reparse points and special files must never
        // open a channel to an object outside the approved disk root.
        std::error_code error;
        fs::create_hard_link(outside / "secret.txt", data / "hard.txt", error);
#if defined(__linux__)
        Require(!error, "Hard-link fixture creation failed");
#endif
        if (!error)
        {
            Require(!provider->Open(root, "hard.txt", Read), "Hard link opened");
            Require(!provider->Open(root, "hard.txt", {false,false,true,false,false,true}), "Hard link truncated");
            Require(!provider->Remove(root, "hard.txt", false), "Hard link removed");
        }
        error.clear();
        fs::create_directory_symlink(outside, data / "link", error);
#if defined(__linux__)
        Require(!error, "Symlink fixture creation failed");
#endif
        if (!error)
        {
            Require(!provider->Open(root, "link/secret.txt", Read), "Intermediate symlink followed");
            Require(!provider->Open(root, "link/new.txt", Create), "Created outside root");
            Require(!provider->MakeDirectory(root, "link/newdir"), "mkdir escaped root");
            Require(!provider->Remove(root, "link/secret.txt", false), "unlink escaped root");
            Require(!provider->Rename(root, "link/secret.txt", root, "stolen"), "rename escaped root");
        }
        else std::cout << "Directory symlink fixture unavailable on this host: " << error.message() << '\n';
#if defined(__linux__)
        Require(::mkfifo((data / "fifo").c_str(), 0600) == 0, "FIFO fixture creation failed");
        Require(!provider->Open(root, "fifo", Read), "FIFO opened");
#endif
#if defined(_WIN32)
        Require(!provider->Open(root, "NUL", Create), "DOS device opened");
        Require(!provider->Open(root, "test. ", Create), "Ambiguous Windows name accepted");
#endif
        Require(DiskRead(outside / "secret.txt") == "SAFE" && !fs::exists(outside / "new.txt"),
            "Host outside file changed");
        auto bounded = Take(NativeFileSystem::Create(data, {1024, 1}));
        { std::ofstream(data / "one"); std::ofstream(data / "two"); }
        ErrorIs(bounded->List(Take(bounded->Root())), ErrorCode::FileSystemNoSpace);
    }

    ServicePolicy Policy()
    {
        return {FileSystemService::Operations(), 2 * 1024 * 1024, 10000, 1024 * 1024};
    }
    void Released(const ServiceScope& scope)
    {
        for (const auto& account : Take(scope.GetResourceUsage(FileSystemService::Descriptors())).accounts)
            Require(account.usedUnits == 0, "Native descriptor lease leaked");
    }
    Module Fixture(Runtime& runtime, const char* name)
    { return Take(runtime.Compile(nexus::test::WatFileToWasm(name))); }

    void ScopeTests()
    {
        auto runtime = Take(Runtime::Create());
        auto root = Take(runtime.Services());
        Require(Take(FileSystemService::DefineDefault(root)) == ProviderInstallStatus::Installed, "Default FS missing");
        Require(Take(FileSystemService::DefineDefault(root)) == ProviderInstallStatus::PreservedExisting, "Default replaced");
        Check(FileSystemService::Register(root)); // legacy setup after defaults
        auto preopen = Fixture(runtime, "preopen.wat");
        auto create = Fixture(runtime, "create.wat");
        auto realm = Take(runtime.CreateRealm());
        auto realmScope = Take(realm.Services());
        auto program = Take(realm.CreateProgram());
        auto programScope = Take(program.Services());
        auto rootBinding = Take(FileSystemService::Resolve(programScope));
        Require(rootBinding.owner && *rootBinding.owner == Take(root.Identity()) &&
            rootBinding.mounts.size() == 1 && rootBinding.mounts[0].guestPath == "/" &&
            !rootBinding.discoveryAllowed, "Default FS resolution or grant incorrect");
        Require(Take(program.MainDomain().RunWasiCommand(preopen)) == 8, "Default granted capability");
        Check(root.SetCapability(FileSystemService::Id(), Capability::Granted, Policy()));
        Require(Take(program.MainDomain().RunWasiCommand(create)) == 0, "Runtime fallback failed");
        Require(Take(program.MainDomain().RunWasiCommand(create)) == 20, "Default memory FS did not persist");

        auto realmStorage = Take(CreateMemoryFileSystem());
        Check(FileSystemService::Define(realmScope, {{"/", realmStorage, Full}}));
        auto realmBinding = Take(FileSystemService::Resolve(programScope));
        Require(*realmBinding.owner == Take(realmScope.Identity()), "Realm override not selected");
        Require(Take(program.MainDomain().RunWasiCommand(create)) == 0, "Realm override failed");

        auto programStorage = Take(CreateMemoryFileSystem());
        Check(FileSystemService::Define(programScope, {{"/", programStorage, Full}}));
        ErrorIs(FileSystemService::Define(programScope, {{"/", realmStorage, Full}}),
            ErrorCode::ServiceConfigurationConflict);
        Require(Take(program.MainDomain().RunWasiCommand(create)) == 0, "Program override failed");
        // An existing name in the parent must not be used when the nearest
        // mount does not contain it.
        (void)Take(realmStorage->Open(Take(realmStorage->Root()), "parentonly", Create));
        Require(Take(program.MainDomain().RunWasiCommand(Fixture(runtime, "no_fallback.wat"))) == 44,
            "Missing file incorrectly fell back to the parent provider");
        auto instanceScope = Take(programScope.CreateChild());
        auto childStorage = Take(CreateMemoryFileSystem());
        Check(FileSystemService::Define(instanceScope, {{"/", childStorage, Full}}));
        const auto instanceBinding = Take(FileSystemService::Resolve(instanceScope));
        Require(*instanceBinding.owner == Take(instanceScope.Identity()) &&
            instanceBinding.mounts[0].provider == childStorage, "Instance-scope override not selected");

        auto explicitStorage = Take(CreateMemoryFileSystem());
        Require(Take(program.MainDomain().RunWasiCommand(create, {{{"/", explicitStorage, Full}}, 8})) == 0,
            "Explicit command override failed");
        WasiCommandOptions noMounts;
        noMounts.inheritFileSystem = false;
        Require(Take(program.MainDomain().RunWasiCommand(preopen, noMounts)) == 8, "Opt-out inherited mounts");
        auto blocked = Take(runtime.CreateRealm());
        auto blockedScope = Take(blocked.Services());
        Check(FileSystemService::Disable(blockedScope));
        auto blockedProgram = Take(blocked.CreateProgram());
        Check(FileSystemService::Define(Take(blockedProgram.Services()), {{"/", explicitStorage, Full}}));
        Require(Take(blockedProgram.MainDomain().RunWasiCommand(preopen)) == 8, "Disabled ancestor bypassed");
        ErrorIs(blockedProgram.MainDomain().RunWasiCommand(preopen, {{{"/", explicitStorage, Full}}, 8}),
            ErrorCode::ServiceCapabilityDenied);
        auto denied = Take(realm.CreateProgram());
        Check(Take(denied.Services()).SetCapability(FileSystemService::Id(), Capability::Denied, {}));
        Require(Take(denied.MainDomain().RunWasiCommand(preopen)) == 8, "Denied inherited discovery exposed mount");
        auto limited = Take(realm.CreateProgram());
        Check(Take(limited.Services()).SetResourceLimit(FileSystemService::Descriptors(), 1));
        ErrorIs(limited.MainDomain().RunWasiCommand(preopen, {{{"/a", realmStorage, Full},
            {"/b", programStorage, Full}}, 8}), ErrorCode::ResourceLimitExceeded);
        Require(Take(FileSystemService::Resolve(Take(denied.Services()))).discoveryAllowed == false, "Denied scope discovery");
        Released(root);

        auto separate = Take(ServiceScope::CreateRoot());
        Check(FileSystemService::Define(separate, {{"/", explicitStorage, Full}}));
        Require(Take(FileSystemService::DefineDefault(separate)) == ProviderInstallStatus::PreservedExisting &&
            Take(FileSystemService::Resolve(separate)).mounts[0].provider == explicitStorage, "Default clobbered custom FS");
        auto disabled = Take(ServiceScope::CreateRoot());
        Check(FileSystemService::Disable(disabled));
        Require(Take(FileSystemService::DefineDefault(disabled)) == ProviderInstallStatus::PreservedExisting &&
            Take(FileSystemService::Resolve(disabled)).disabled, "Default re-enabled disabled FS");
    }

    class ResourceFileSystem final : public NativeFileSystem
    {
    public:
        ResourceFileSystem(NativeFileSystemRoot root, std::shared_ptr<NativeFileSystem> accounts,
            ServiceScopeId allowed)
            : NativeFileSystem(std::move(root)), m_accounts(std::move(accounts)), m_allowed(allowed) {}
        std::atomic<unsigned> routes{0};
    protected:
        Result<FileSystemRoute> ResolvePath(const FileSystemPathRequest& request) override
        {
            constexpr std::string_view prefix = ":accounts/";
            if (request.path.substr(0, prefix.size()) != prefix)
                return NativeFileSystem::ResolvePath(request);
            ++routes;
            auto root = m_accounts->Root();
            if (!root) return root.GetError();
            return FileSystemRoute{m_accounts, std::move(root).Value(), std::string(request.path.substr(prefix.size()))};
        }
        Result<FileSystemMountRights> AuthorizePath(const FileSystemPathRequest& request,
            const FileSystemRoute& route) override
        {
            if (!route.provider) return Full;
            bool allowed = std::any_of(request.context.accounts.begin(), request.context.accounts.end(),
                [&](const auto& account) { return account.scope == m_allowed; });
            if (!allowed || !(request.mountScope == m_allowed))
                return Error{ErrorCode::ServiceCapabilityDenied, "Caller not authorized for accounts"};
            if (request.operation != FileSystemPathOperation::Open && request.operation != FileSystemPathOperation::Stat)
                return Error{ErrorCode::ServiceCapabilityDenied, "Alias is read-only"};
            return FileSystemMountRights{};
        }
    private:
        std::shared_ptr<NativeFileSystem> m_accounts;
        ServiceScopeId m_allowed;
    };

    [[maybe_unused]] void AliasTests(const char* compiledGuest)
    {
        TempDirectory temp;
        const auto accounts = temp.path / "accounts";
        const auto resource = temp.path / "resource";
        fs::create_directory(accounts);
        fs::create_directory(resource);
        { std::ofstream out(accounts / "meta.xml"); out << "accounts"; }
        { std::ofstream out(resource / "meta.xml"); out << "resource"; }
        auto runtime = Take(Runtime::Create());
        auto root = Take(runtime.Services());
        Check(RegisterWasiServices(root));
        (void)Take(DefineDefaultProviders(root));
        Check(root.SetCapability(FileSystemService::Id(), Capability::Granted, Policy()));
        Check(root.SetCapability(ArgumentsService::Id(), Capability::Granted, {{"args_sizes_get", "args_get"}}));
        Check(root.SetCapability(EnvironmentService::Id(), Capability::Granted, {{"environ_sizes_get", "environ_get"}}));
        Check(root.SetCapability(OutputService::Id(), Capability::Granted, {{"stdout", "stderr"}}));
        auto realm = Take(runtime.CreateRealm());
        auto program = Take(realm.CreateProgram());
        auto scope = Take(program.Services());
        auto accountProvider = Take(NativeFileSystem::Create(accounts));
        auto provider = std::make_shared<ResourceFileSystem>(Take(NativeFileSystem::OpenRoot(resource)),
            accountProvider, Take(scope.Identity()));
        Check(FileSystemService::Define(scope, {{"/", provider, Full}}));
        auto alias = Fixture(runtime, "alias.wat");
        const auto aliasResult = Take(program.MainDomain().RunWasiCommand(alias));
        if (aliasResult != 0) throw std::runtime_error("Alias fixture exit " + std::to_string(aliasResult));
        auto unauthorized = Take(realm.CreateProgram());
        Check(FileSystemService::Define(Take(unauthorized.Services()), {{"/", provider, Full}}));
        auto denied = Fixture(runtime, "alias_denied.wat");
        Require(Take(unauthorized.MainDomain().RunWasiCommand(denied)) == 76, "Alias ACL bypassed");
        Require(provider->routes >= 4, "Path hook did not run");
        if (compiledGuest)
        {
            std::ifstream file(compiledGuest, std::ios::binary);
            Require(static_cast<bool>(file), "Could not open compiled guest");
            std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            auto module = Take(runtime.Compile(bytes));
            const auto result = Take(program.MainDomain().RunWasiCommand(module));
            if (result != 0) throw std::runtime_error("Native C++ guest exit " + std::to_string(result));
            Require(DiskRead(resource / "created.txt") == "native guest", "Guest disk write missing");
        }
        Require(DiskRead(accounts / "meta.xml") == "accounts", "Alias mutated target");
        Require(DiskRead(resource / "meta.xml") == "resource", "Alias resolved locally");
        Released(root);
    }
}

int main(int argc, char** argv)
{
    try
    {
        if (argc == 1) ScopeTests();
#if defined(__linux__) || defined(_WIN32)
        if (argc == 1) NativeTests();
        AliasTests(argc > 1 ? argv[1] : nullptr);
#else
        (void)argv;
        std::cout << "Native backend unavailable on this platform\n";
#endif
        std::cout << "Native filesystem tests passed\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
