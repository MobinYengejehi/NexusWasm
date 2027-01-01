#include <nexuswasm/DefaultProviders.hpp>
#include <nexuswasm/OutputService.hpp>
#include <nexuswasm/Service.hpp>
#include <nexuswasm/WasiServices.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <sstream>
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

    void Grant(
        const nexus::ServiceScope& scope,
        const nexus::ServiceId& service,
        std::vector<std::string> operations,
        const std::size_t maxRequestBytes = 1024,
        const std::uint64_t maxCalls = 100,
        const std::size_t maxResponseBytes = 1024 * 1024
    )
    {
        RequireResult(scope.SetCapability(
            service,
            nexus::Capability::Granted,
            nexus::ServicePolicy{
                std::move(operations),
                maxRequestBytes,
                maxCalls,
                maxResponseBytes
            }
        ));
    }

    void RegisterWasi(const nexus::ServiceScope& root)
    {
        RequireResult(nexus::RegisterWasiServices(root));
    }

    void TestDefaultProviderInstallationAndHostStreams()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        RegisterWasi(root);

        std::string customOutput;
        RequireResult(nexus::OutputService::DefineProvider(
            root,
            [&customOutput](const nexus::RequestContext&, const nexus::OutputStream, const nexus::ServicePayload& bytes) -> nexus::Result<void>
            {
                customOutput.append(bytes.begin(), bytes.end());
                return {};
            }
        ));

        std::istringstream input{ "line from host\n" };
        std::ostringstream output;
        std::ostringstream error;

        nexus::DefaultProviderOptions options;
        options.standardInput = &input;
        options.standardOutput = &output;
        options.standardError = &error;
        options.arguments = { "guest-app", "--mode", "safe" };
        options.environment = { { "APP_MODE", "safe" } };

        const auto report = Take(nexus::DefineDefaultProviders(root, std::move(options)));
        Require(report.entries.size() == 7, "Default provider report omitted a service");
        Require(report.InstalledCount() == 6, "Incorrect number of default providers installed");
        Require(report.PreservedExistingCount() == 1, "Custom output provider was not preserved");

        const auto outputEntry = std::find_if(
            report.entries.begin(), report.entries.end(),
            [](const nexus::DefaultProviderEntry& entry)
            {
                return entry.service == nexus::OutputService::Id();
            }
        );
        Require(outputEntry != report.entries.end(), "Output provider status missing");
        Require(outputEntry->status == nexus::ProviderInstallStatus::PreservedExisting,
            "Default output provider replaced the custom Runtime provider");

        // Installing providers must not grant authority.
        auto deniedOutput = nexus::OutputService::Write(
            root,
            nexus::OutputService::WasiPreview1Frontend(),
            nexus::OutputStream::Stdout,
            nexus::ServicePayload{ 'x' }
        );
        Require(!deniedOutput && deniedOutput.GetError().Code() == nexus::ErrorCode::ServiceCapabilityDenied,
            "Default provider installation implicitly granted Output capability");
        Require(customOutput.empty(), "Denied output request reached the provider");

        Grant(root, nexus::OutputService::Id(), { "stdout", "stderr" });
        Grant(root, nexus::StandardInputService::Id(), { "stdin" });
        Grant(root, nexus::ArgumentsService::Id(), { "args_get", "args_sizes_get" });
        Grant(root, nexus::EnvironmentService::Id(), { "environ_get", "environ_sizes_get" });
        Grant(root, nexus::ClockService::Id(), { "clock_time_get", "clock_res_get" });
        Grant(root, nexus::RandomService::Id(), { "random_get" });

        RequireResult(nexus::OutputService::Write(
            root,
            nexus::OutputService::WasiPreview1Frontend(),
            nexus::OutputStream::Stdout,
            nexus::ServicePayload{ 'c', 'u', 's', 't', 'o', 'm' }
        ));
        Require(customOutput == "custom", "Custom Runtime output provider did not remain selected");
        Require(output.str().empty(), "Default output provider ran despite a custom provider");

        const auto line = Take(nexus::StandardInputService::Read(
            root,
            nexus::StandardInputService::WasiPreview1Frontend(),
            128
        ));
        Require(std::string(line.begin(), line.end()) == "line from host\n", "Default stdin provider returned incorrect bytes");
        const auto eof = Take(nexus::StandardInputService::Read(
            root,
            nexus::StandardInputService::WasiPreview1Frontend(),
            128
        ));
        Require(eof.empty(), "Default stdin provider did not report EOF");

        const auto arguments = Take(nexus::ArgumentsService::Get(root, nexus::ArgumentsService::WasiPreview1Frontend()));
        Require(arguments == std::vector<std::string>{ "guest-app", "--mode", "safe" }, "Default arguments provider returned incorrect values");

        const auto environment = Take(nexus::EnvironmentService::Get(root, nexus::EnvironmentService::WasiPreview1Frontend()));
        Require(environment == nexus::WasiEnvironment{ { "APP_MODE", "safe" } }, "Default environment provider returned incorrect values");

        const auto realtime = Take(nexus::ClockService::GetTime(root, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::Realtime, 0));
        const auto monotonic = Take(nexus::ClockService::GetTime(root, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::Monotonic, 0));
        const auto processCpu = Take(nexus::ClockService::GetTime(root, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::ProcessCpuTime, 0));
        const auto resolution = Take(nexus::ClockService::GetResolution(root, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::Realtime));
        Require(realtime != 0 && monotonic != 0 && resolution != 0, "Default clock provider returned an invalid clock value");
        static_cast<void>(processCpu);
        const auto threadCpu = nexus::ClockService::GetTime(root, nexus::ClockService::WasiPreview1Frontend(), nexus::WasiClockId::ThreadCpuTime, 0);
        Require(!threadCpu, "Portable default clock unexpectedly claimed thread CPU-time support");

        const auto random = Take(nexus::RandomService::GetBytes(root, nexus::RandomService::WasiPreview1Frontend(), 32));
        Require(random.size() == 32, "Default random provider returned an incorrect byte count");

        nexus::DefaultProviderOptions repeatedOptions;
        repeatedOptions.standardInput = &input;
        repeatedOptions.standardOutput = &output;
        repeatedOptions.standardError = &error;
        repeatedOptions.arguments = { "ignored" };
        repeatedOptions.environment = { { "IGNORED", "yes" } };
        const auto repeated = Take(nexus::DefineDefaultProviders(root, std::move(repeatedOptions)));
        Require(repeated.entries.size() == 7, "Repeated default provider report omitted a service");
        Require(repeated.InstalledCount() == 0 && repeated.PreservedExistingCount() == 7,
            "Default provider installation was not idempotent");
    }

    void TestDefaultOutputProviderAndOptions()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        RegisterWasi(root);

        std::ostringstream output;
        std::ostringstream error;
        nexus::DefaultProviderOptions options;
        options.installStandardInput = false;
        options.installArguments = false;
        options.installEnvironment = false;
        options.installClock = false;
        options.installRandom = false;
        options.installFileSystem = false;
        options.standardOutput = &output;
        options.standardError = &error;

        const auto report = Take(nexus::DefineDefaultProviders(root, std::move(options)));
        Require(report.entries.size() == 1 && report.InstalledCount() == 1,
            "Selective default provider installation did not honor options");

        Grant(root, nexus::OutputService::Id(), { "stdout", "stderr" });
        RequireResult(nexus::OutputService::Write(
            root,
            nexus::OutputService::WasiPreview1Frontend(),
            nexus::OutputStream::Stdout,
            nexus::ServicePayload{ 'o', 'u', 't' }
        ));
        RequireResult(nexus::OutputService::Write(
            root,
            nexus::OutputService::WasiPreview1Frontend(),
            nexus::OutputStream::Stderr,
            nexus::ServicePayload{ 'e', 'r', 'r' }
        ));
        Require(output.str() == "out" && error.str() == "err", "Default output provider did not route stdout/stderr separately");

        auto child = Take(root.CreateChild());
        auto childInstall = nexus::DefineDefaultProviders(child);
        Require(!childInstall && childInstall.GetError().Code() == nexus::ErrorCode::ServiceConfigurationConflict,
            "Default providers were allowed outside the Runtime scope");

        nexus::DefaultProviderOptions childDisabled;
        childDisabled.installStandardInput = false;
        childDisabled.installOutput = false;
        childDisabled.installArguments = false;
        childDisabled.installEnvironment = false;
        childDisabled.installClock = false;
        childDisabled.installRandom = false;
        childDisabled.installFileSystem = false;
        auto childDisabledInstall = nexus::DefineDefaultProviders(child, std::move(childDisabled));
        Require(!childDisabledInstall && childDisabledInstall.GetError().Code() == nexus::ErrorCode::ServiceConfigurationConflict,
            "An all-disabled default provider configuration bypassed Runtime-scope validation");

        auto emptyRoot = Take(nexus::ServiceScope::CreateRoot());
        RegisterWasi(emptyRoot);
        nexus::DefaultProviderOptions disabled;
        disabled.installStandardInput = false;
        disabled.installOutput = false;
        disabled.installArguments = false;
        disabled.installEnvironment = false;
        disabled.installClock = false;
        disabled.installRandom = false;
        disabled.installFileSystem = false;
        const auto emptyReport = Take(nexus::DefineDefaultProviders(emptyRoot, std::move(disabled)));
        Require(emptyReport.entries.empty(), "Disabled defaults were unexpectedly installed");
    }

    void TestHierarchicalResourceReservations()
    {
        const nexus::ResourceId workers{ "nexus.thread.concurrent" };
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto firstProgram = Take(realm.CreateChild());
        auto secondProgram = Take(realm.CreateChild());

        RequireResult(root.SetResourceLimit(workers, 100));
        RequireResult(realm.SetResourceLimit(workers, 5));
        RequireResult(firstProgram.SetResourceLimit(workers, 3));
        const auto duplicateLimit = root.SetResourceLimit(workers, 101);
        Require(!duplicateLimit && duplicateLimit.GetError().Code() == nexus::ErrorCode::ResourceLimitConfigurationConflict,
            "Duplicate resource limit configuration was accepted");
        const auto invalidResource = root.SetResourceLimit(nexus::ResourceId{ "invalid resource name" }, 1);
        Require(!invalidResource && invalidResource.GetError().Code() == nexus::ErrorCode::InvalidResourceRequest,
            "Invalid resource identity was accepted");

        auto first = Take(firstProgram.ReserveResource(workers, 3));
        Require(first.IsActive(), "Successful reservation did not return an active lease");

        auto blockedByProgram = firstProgram.ReserveResource(workers, 1);
        Require(!blockedByProgram && blockedByProgram.GetError().Code() == nexus::ErrorCode::ResourceLimitExceeded,
            "Program resource limit was not enforced");

        auto blockedByRealm = secondProgram.ReserveResource(workers, 3);
        Require(!blockedByRealm && blockedByRealm.GetError().Code() == nexus::ErrorCode::ResourceLimitExceeded,
            "Realm resource limit was not enforced across sibling Programs");

        auto usage = Take(secondProgram.GetResourceUsage(workers));
        Require(usage.accounts.size() == 3, "Resource usage did not include the full scope chain");
        Require(usage.accounts[0].usedUnits == 3 && usage.accounts[1].usedUnits == 3,
            "Ancestor resource usage did not include descendant reservations");
        Require(usage.accounts[2].usedUnits == 0, "Failed reservation partially charged the target Program");
        Require(usage.effectiveLimit == 5 && usage.availableUnits == 2,
            "Effective resource limit did not use the most restrictive ancestor");

        first.Reset();
        Require(!first.IsActive(), "Reset did not release the reservation handle");
        auto second = Take(secondProgram.ReserveResource(workers, 2));
        Require(second.IsActive(), "Released resource capacity was not reusable");
        auto afterSecond = Take(secondProgram.GetResourceUsage(workers));
        Require(afterSecond.accounts[0].usedUnits == 2 && afterSecond.accounts[1].usedUnits == 2,
            "Resource reservation counters were not released at all ancestors");

        auto zero = secondProgram.ReserveResource(workers, 0);
        Require(!zero && zero.GetError().Code() == nexus::ErrorCode::InvalidResourceRequest,
            "Zero-unit resource reservation was accepted");

        auto parentLimitedRoot = Take(nexus::ServiceScope::CreateRoot());
        auto parentLimitedChild = Take(parentLimitedRoot.CreateChild());
        RequireResult(parentLimitedRoot.SetResourceLimit(workers, 2));
        RequireResult(parentLimitedChild.SetResourceLimit(workers, 20));
        auto cannotWiden = parentLimitedChild.ReserveResource(workers, 3);
        Require(!cannotWiden && cannotWiden.GetError().Code() == nexus::ErrorCode::ResourceLimitExceeded,
            "Child resource limit widened its parent's limit");
    }

    void TestConcurrentResourceReservations()
    {
        const nexus::ResourceId sockets{ "nexus.network.sockets" };
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        RequireResult(root.SetResourceLimit(sockets, 4));

        constexpr std::size_t workerCount = 12;
        std::atomic<std::size_t> successes{ 0 };
        std::mutex barrierMutex;
        std::condition_variable barrier;
        std::size_t arrived = 0;
        bool release = false;
        std::vector<std::thread> threads;
        threads.reserve(workerCount);

        for (std::size_t i = 0; i < workerCount; ++i)
        {
            threads.emplace_back([&]
            {
                nexus::ResourceReservation reservation;
                auto attempt = program.ReserveResource(sockets);
                if (attempt)
                {
                    reservation = std::move(attempt).Value();
                    ++successes;
                }

                std::unique_lock<std::mutex> lock{ barrierMutex };
                ++arrived;
                if (arrived == workerCount)
                {
                    release = true;
                    barrier.notify_all();
                }
                else
                {
                    barrier.wait(lock, [&] { return release; });
                }
            });
        }

        for (auto& thread : threads)
        {
            thread.join();
        }

        Require(successes == 4, "Concurrent reservations exceeded or underused the configured quota");
        const auto usage = Take(program.GetResourceUsage(sockets));
        Require(usage.accounts.front().usedUnits == 0 && usage.availableUnits == 4,
            "Concurrent reservation leases did not release all ancestor usage");
    }

    void TestResponseBytePolicy()
    {
        auto root = Take(nexus::ServiceScope::CreateRoot());
        auto realm = Take(root.CreateChild());
        const nexus::ServiceId service{ "test.response_limit" };
        const nexus::FrontendId frontend{ "test.response_frontend", 1 };
        RequireResult(root.RegisterService({ service, 1, { "read" } }));
        RequireResult(root.RegisterFrontend(service, frontend));
        Grant(root, service, { "read" }, 16, 10, 8);
        Grant(realm, service, { "read" }, 16, 10, 4);
        RequireResult(root.DefineProvider(service, 1,
            [](const nexus::RequestContext&, const nexus::ServicePayload&) -> nexus::Result<nexus::ServicePayload>
            {
                return nexus::ServicePayload{ 1, 2, 3, 4, 5 };
            }
        ));

        const auto response = realm.Dispatch({ service, 1, frontend, "read", {} });
        Require(!response && response.GetError().Code() == nexus::ErrorCode::ServicePolicyDenied,
            "Provider response byte limit or child policy intersection was not enforced");
        Require(Take(root.GetResourceAccount(service)).usedCalls == 1 &&
                Take(realm.GetResourceAccount(service)).usedCalls == 1,
            "Provider response limit failure was not charged as a dispatched call at every scope");
    }
}

int main()
{
    try
    {
        TestDefaultProviderInstallationAndHostStreams();
        TestDefaultOutputProviderAndOptions();
        TestHierarchicalResourceReservations();
        TestConcurrentResourceReservations();
        TestResponseBytePolicy();

        std::cout
            << "NexusWasm provider and governance tests passed.\n"
            << "  optional Runtime default providers and custom-provider preservation\n"
            << "  no implicit capability grants\n"
            << "  standard streams, arguments, environment, clock and random defaults\n"
            << "  hierarchical RAII resource reservations and concurrent quota enforcement\n"
            << "  provider response byte policy\n";
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "FAILED: " << exception.what() << '\n';
        return 1;
    }
}
