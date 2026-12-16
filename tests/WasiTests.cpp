#include <nexuswasm/OutputService.hpp>
#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/WasiServices.hpp>

#include <algorithm>

#include "TestWat.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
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

    struct Capture final
    {
        std::string stdoutText;
        std::string stderrText;
        std::vector<nexus::ServiceScopeId> origins;
    };

    void DefineCapture(const nexus::ServiceScope& scope, Capture& capture)
    {
        RequireResult(nexus::OutputService::DefineProvider(scope,
            [&capture](const nexus::RequestContext& context, const nexus::OutputStream stream, const nexus::ServicePayload& bytes) -> nexus::Result<void>
            {
                Require(context.service == nexus::OutputService::Id(), "Output service identity");
                Require(context.frontend == nexus::OutputService::WasiPreview1Frontend(), "WASI frontend identity");
                Require(context.origin.kind == nexus::ServiceScopeKind::Instance, "Command instance origin");
                Require(context.accounts.size() == 4, "Hierarchy accounting");
                auto& text = stream == nexus::OutputStream::Stdout ? capture.stdoutText : capture.stderrText;
                text.append(bytes.begin(), bytes.end());
                capture.origins.push_back(context.origin);
                return {};
            }
        ));
    }

    nexus::Module CompileFixture(nexus::Runtime& runtime, const std::string_view name)
    {
        return Take(runtime.Compile(nexus::test::WatFileToWasm(name)));
    }


    void DefineNonOutputProviders(const nexus::ServiceScope& root)
    {
        RequireResult(nexus::ArgumentsService::DefineProvider(root,
            [](const nexus::RequestContext&) -> nexus::Result<std::vector<std::string>>
            {
                return std::vector<std::string>{};
            }
        ));
        RequireResult(nexus::EnvironmentService::DefineProvider(root,
            [](const nexus::RequestContext&) -> nexus::Result<nexus::WasiEnvironment>
            {
                return nexus::WasiEnvironment{};
            }
        ));
        RequireResult(nexus::ClockService::DefineProvider(root,
            [](const nexus::RequestContext&, const nexus::WasiClockRequest& request) -> nexus::Result<std::uint64_t>
            {
                using namespace std::chrono;
                if (request.resolution)
                {
                    return std::uint64_t{ 1 };
                }
                if (request.clock == nexus::WasiClockId::Realtime)
                {
                    return static_cast<std::uint64_t>(duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count());
                }
                if (request.clock == nexus::WasiClockId::Monotonic)
                {
                    return static_cast<std::uint64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
                }
                return nexus::Error{ nexus::ErrorCode::InvalidServiceRequest, "Unsupported clock ID." };
            }
        ));
        RequireResult(nexus::RandomService::DefineProvider(root,
            [](const nexus::RequestContext&, const std::uint32_t count) -> nexus::Result<nexus::ServicePayload>
            {
                std::random_device source;
                nexus::ServicePayload bytes(count);
                for (auto& byte : bytes)
                {
                    byte = static_cast<std::uint8_t>(source());
                }
                return bytes;
            }
        ));
        RequireResult(nexus::StandardInputService::DefineProvider(root,
            [](const nexus::RequestContext&, const std::uint32_t) -> nexus::Result<nexus::ServicePayload>
            {
                return nexus::ServicePayload{}; // EOF for tests that do not supply input.
            }
        ));

        RequireResult(root.SetCapability(nexus::ArgumentsService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "args_sizes_get", "args_get" }, 64, 100 }));
        RequireResult(root.SetCapability(nexus::EnvironmentService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "environ_sizes_get", "environ_get" }, 64, 100 }));
        RequireResult(root.SetCapability(nexus::ClockService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "clock_time_get", "clock_res_get" }, 32, 100 }));
        RequireResult(root.SetCapability(nexus::RandomService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "random_get" }, 16, 100 }));
        RequireResult(root.SetCapability(nexus::StandardInputService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "stdin" }, 4, 100 }));
    }

    void RunServiceTests()
    {
        auto runtime = Take(nexus::Runtime::Create());
        auto root = Take(runtime.Services());
        RequireResult(nexus::RegisterWasiServices(root));

        std::size_t argumentCalls = 0;
        std::size_t environmentCalls = 0;
        std::vector<std::string> argumentOperations;
        std::vector<std::string> environmentOperations;
        std::size_t clockCalls = 0;
        std::size_t randomCalls = 0;
        std::size_t inputCalls = 0;

        RequireResult(nexus::ArgumentsService::DefineProvider(root,
            [&argumentCalls, &argumentOperations](const nexus::RequestContext& context) -> nexus::Result<std::vector<std::string>>
            {
                ++argumentCalls;
                argumentOperations.push_back(context.operation);
                return std::vector<std::string>{ "alpha", "beta" };
            }
        ));
        RequireResult(nexus::EnvironmentService::DefineProvider(root,
            [&environmentCalls, &environmentOperations](const nexus::RequestContext& context) -> nexus::Result<nexus::WasiEnvironment>
            {
                ++environmentCalls;
                environmentOperations.push_back(context.operation);
                return nexus::WasiEnvironment{ { "MODE", "test" } };
            }
        ));
        RequireResult(nexus::ClockService::DefineProvider(root,
            [&clockCalls](const nexus::RequestContext&, const nexus::WasiClockRequest& request) -> nexus::Result<std::uint64_t>
            {
                ++clockCalls;
                return request.resolution ? std::uint64_t{ 10 } : std::uint64_t{ 123456 };
            }
        ));
        RequireResult(nexus::RandomService::DefineProvider(root,
            [&randomCalls](const nexus::RequestContext&, const std::uint32_t count) -> nexus::Result<nexus::ServicePayload>
            {
                ++randomCalls;
                nexus::ServicePayload bytes(count);
                for (std::size_t i = 0; i < bytes.size(); ++i)
                {
                    bytes[i] = static_cast<std::uint8_t>(i + 1);
                }
                return bytes;
            }
        ));
        RequireResult(nexus::StandardInputService::DefineProvider(root,
            [&inputCalls](const nexus::RequestContext& context, const std::uint32_t maxByteCount) -> nexus::Result<nexus::ServicePayload>
            {
                ++inputCalls;
                Require(context.service == nexus::StandardInputService::Id(), "Standard input service identity");
                Require(context.operation == "stdin", "Standard input operation identity");
                Require(maxByteCount == 8, "Standard input requested capacity");
                return inputCalls == 1 ? nexus::ServicePayload{ 'h', 'e', 'l', 'l', 'o' } : nexus::ServicePayload{};
            }
        ));

        RequireResult(root.SetCapability(nexus::ArgumentsService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "args_sizes_get", "args_get" }, 64, 20 }));
        RequireResult(root.SetCapability(nexus::EnvironmentService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "environ_sizes_get", "environ_get" }, 64, 20 }));
        RequireResult(root.SetCapability(nexus::ClockService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "clock_time_get", "clock_res_get" }, 32, 20 }));
        RequireResult(root.SetCapability(nexus::RandomService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "random_get" }, 16, 20 }));
        RequireResult(root.SetCapability(nexus::StandardInputService::Id(), nexus::Capability::Granted,
            nexus::ServicePolicy{ { "stdin" }, 4, 100 }));

        auto module = CompileFixture(runtime, "services.wat");
        auto realm = Take(runtime.CreateRealm());
        auto program = Take(realm.CreateProgram());
        Require(Take(program.MainDomain().RunWasiCommand(module)) == 0, "WASI argument/environment/clock/random guest failed");
        Require(argumentCalls == 2 && environmentCalls == 2 && clockCalls == 2 && randomCalls == 1,
            "WASI services did not dispatch the expected number of operations");
        Require(argumentOperations == std::vector<std::string>{ "args_sizes_get", "args_get" },
            "Arguments operations were not independently dispatched");
        Require(environmentOperations == std::vector<std::string>{ "environ_sizes_get", "environ_get" },
            "Environment operations were not independently dispatched");
        Require(Take(root.GetResourceAccount(nexus::ArgumentsService::Id())).usedCalls == 2, "Arguments quota accounting");
        Require(Take(root.GetResourceAccount(nexus::EnvironmentService::Id())).usedCalls == 2, "Environment quota accounting");
        Require(Take(root.GetResourceAccount(nexus::ClockService::Id())).usedCalls == 2, "Clock quota accounting");
        Require(Take(root.GetResourceAccount(nexus::RandomService::Id())).usedCalls == 1, "Random quota accounting");

        auto restricted = Take(realm.CreateProgram());
        auto restrictedScope = Take(restricted.Services());
        RequireResult(restrictedScope.SetCapability(nexus::ClockService::Id(), nexus::Capability::Denied, {}));
        auto deniedClock = CompileFixture(runtime, "denied_clock.wat");
        Require(Take(restricted.MainDomain().RunWasiCommand(deniedClock)) == 0, "Clock capability denial was not translated to NOTCAPABLE");
        Require(clockCalls == 2, "Denied clock request reached the provider");

        auto stdinModule = CompileFixture(runtime, "stdin.wat");
        Require(Take(program.MainDomain().RunWasiCommand(stdinModule)) == 0, "WASI stdin guest failed");
        Require(inputCalls == 2, "Standard input did not deliver bytes and EOF");
        Require(Take(root.GetResourceAccount(nexus::StandardInputService::Id())).usedCalls == 2,
            "Standard input call accounting");

        auto deniedInputProgram = Take(realm.CreateProgram());
        auto deniedInputScope = Take(deniedInputProgram.Services());
        RequireResult(deniedInputScope.SetCapability(nexus::StandardInputService::Id(), nexus::Capability::Denied, {}));
        auto deniedInputModule = CompileFixture(runtime, "stdin_denied.wat");
        Require(Take(deniedInputProgram.MainDomain().RunWasiCommand(deniedInputModule)) == 0,
            "Standard input capability denial was not translated to NOTCAPABLE");
        Require(inputCalls == 2, "Denied standard input request reached provider");
    }

    void RunTests(const char* guestPath)
    {
        auto runtime = Take(nexus::Runtime::Create());
        auto root = Take(runtime.Services());
        RequireResult(nexus::RegisterWasiServices(root));
        DefineNonOutputProviders(root);
        auto realm = Take(runtime.CreateRealm());
        auto program = Take(realm.CreateProgram());
        auto output = CompileFixture(runtime, "output.wat");

        // A provider alone never grants authority.
        Capture rootCapture;
        DefineCapture(root, rootCapture);
        Require(Take(program.MainDomain().RunWasiCommand(output)) == 76, "Default-denied output");
        Require(rootCapture.origins.empty(), "Denied output reached provider");
        Require(Take(root.GetResourceAccount(nexus::OutputService::Id())).usedCalls == 0, "Denied request charged quota");

        RequireResult(root.SetCapability(nexus::OutputService::Id(), nexus::Capability::Granted, nexus::ServicePolicy{ { "stdout", "stderr" }, 65536, 100 }));
        Require(Take(program.MainDomain().RunWasiCommand(output)) == 0, "Output command");
        Require(rootCapture.stdoutText == "hello world\n" && rootCapture.stderrText == "err\n", "Captured output");
        Require(rootCapture.origins.size() == 2 && rootCapture.origins[0] == rootCapture.origins[1], "Single instance per command");
        Require(Take(root.GetResourceAccount(nexus::OutputService::Id())).usedCalls == 2, "Output calls charged");

        auto other = Take(realm.CreateProgram());
        auto otherScope = Take(other.Services());
        Capture otherCapture;
        DefineCapture(otherScope, otherCapture);
        Require(Take(other.MainDomain().RunWasiCommand(output)) == 0, "Program provider override");
        Require(otherCapture.stdoutText == "hello world\n" && otherCapture.stderrText == "err\n", "Isolated program output");
        Require(rootCapture.origins.size() == 2, "Root provider received override output");
        Require(!(rootCapture.origins[0] == otherCapture.origins[0]), "Instance scopes reused between Programs");
        Require(Take(other.MainDomain().RunWasiCommand(output)) == 0, "Repeat command");
        Require(!(otherCapture.origins[0] == otherCapture.origins[2]), "Fresh instance per run");

        auto restricted = Take(realm.CreateProgram());
        auto restrictedScope = Take(restricted.Services());
        RequireResult(restrictedScope.SetCapability(nexus::OutputService::Id(), nexus::Capability::Granted, nexus::ServicePolicy{ { "stdout" }, 65536, 10 }));
        Capture restrictedCapture;
        DefineCapture(restrictedScope, restrictedCapture);
        Require(Take(restricted.MainDomain().RunWasiCommand(output)) == 76, "stderr policy denial");
        Require(restrictedCapture.stdoutText == "hello world\n" && restrictedCapture.stderrText.empty(), "Restricted streams");

        auto quota = Take(realm.CreateProgram());
        auto quotaScope = Take(quota.Services());
        RequireResult(quotaScope.SetCapability(nexus::OutputService::Id(), nexus::Capability::Granted, nexus::ServicePolicy{ { "stdout", "stderr" }, 65536, 1 }));
        Require(Take(quota.MainDomain().RunWasiCommand(output)) == 76, "Quota maps to NOTCAPABLE");
        Require(Take(quota.MainDomain().RunWasiCommand(output)) == 76, "Quota preserved across commands");

        auto bounded = Take(realm.CreateProgram());
        auto boundedScope = Take(bounded.Services());
        RequireResult(boundedScope.SetCapability(nexus::OutputService::Id(), nexus::Capability::Granted, nexus::ServicePolicy{ { "stdout", "stderr" }, 4, 10 }));
        Require(Take(bounded.MainDomain().RunWasiCommand(output)) == 76, "Request byte policy");

        auto failing = Take(realm.CreateProgram());
        RequireResult(nexus::OutputService::DefineProvider(Take(failing.Services()),
            [](const nexus::RequestContext&, nexus::OutputStream, const nexus::ServicePayload&) -> nexus::Result<void>
            {
                throw std::runtime_error{ "Provider failure" };
            }
        ));
        Require(Take(failing.MainDomain().RunWasiCommand(output)) == 29, "Provider exception maps to IO");

        const auto before = Take(root.GetResourceAccount(nexus::OutputService::Id())).usedCalls;
        const auto inputBefore = Take(root.GetResourceAccount(nexus::StandardInputService::Id())).usedCalls;
        auto invalid = CompileFixture(runtime, "invalid_memory.wat");
        Require(Take(program.MainDomain().RunWasiCommand(invalid)) == 0, "Invalid guest ABI checks");
        Require(Take(root.GetResourceAccount(nexus::OutputService::Id())).usedCalls == before, "Invalid output pointers charged quota");
        Require(Take(root.GetResourceAccount(nexus::StandardInputService::Id())).usedCalls == inputBefore,
            "Invalid input pointers charged quota");

        auto exit = CompileFixture(runtime, "exit.wat");
        Require(Take(program.MainDomain().RunWasiCommand(exit)) == 37, "proc_exit is not a trap result");
        auto startExit = CompileFixture(runtime, "start_exit.wat");
        Require(Take(program.MainDomain().RunWasiCommand(startExit)) == 5, "Exit during module start");
        auto trap = CompileFixture(runtime, "trap.wat");
        auto trapped = program.MainDomain().RunWasiCommand(trap);
        Require(!trapped, "Genuine trap reported as exit");
        auto unknown = CompileFixture(runtime, "unknown_import.wat");
        Require(!program.MainDomain().RunWasiCommand(unknown), "Unexpected filesystem import linked");
        auto wrong = CompileFixture(runtime, "wrong_signature.wat");
        auto wrongResult = program.MainDomain().RunWasiCommand(wrong);
        Require(!wrongResult && wrongResult.GetError().Code() == nexus::ErrorCode::SignatureMismatch, "Invalid command entrypoint");
        auto wrongImport = CompileFixture(runtime, "wrong_import_type.wat");
        Require(!program.MainDomain().RunWasiCommand(wrongImport), "Wrong WASI import signature linked");
        Require(Take(program.MainDomain().RunWasiCommand(exit)) == 37, "Recovery after failure");

        auto foreignRuntime = Take(nexus::Runtime::Create());
        auto foreign = CompileFixture(foreignRuntime, "exit.wat");
        auto mismatch = program.MainDomain().RunWasiCommand(foreign);
        Require(!mismatch && mismatch.GetError().Code() == nexus::ErrorCode::RuntimeMismatch, "Runtime mismatch");

        auto asyncModule = CompileFixture(runtime, "async_guard.wat");
        auto asyncInstance = Take(program.MainDomain().Instantiate(asyncModule));
        {
            auto call = Take(asyncInstance.CallAsync<std::int32_t>("run"));
            auto busy = program.MainDomain().RunWasiCommand(exit);
            Require(!busy && busy.GetError().Code() == nexus::ErrorCode::StoreBusy, "Active async future did not block WASI command");
        }
        Require(Take(program.MainDomain().RunWasiCommand(exit)) == 37, "Recovery after native future cancellation");

        // Provider reentry must not start a second operation on the same Domain.
        auto reentrant = Take(realm.CreateProgram());
        bool guarded = false;
        RequireResult(nexus::OutputService::DefineProvider(Take(reentrant.Services()),
            [&reentrant, &exit, &guarded](const nexus::RequestContext&, nexus::OutputStream, const nexus::ServicePayload&) -> nexus::Result<void>
            {
                auto nested = reentrant.MainDomain().RunWasiCommand(exit);
                guarded = !nested && nested.GetError().Code() == nexus::ErrorCode::StoreBusy;
                Require(guarded, "WASI command reentry was not blocked");
                return {};
            }
        ));
        Require(Take(reentrant.MainDomain().RunWasiCommand(output)) == 0 && guarded, "Store guard and reentry recovery");

        if (guestPath != nullptr)
        {
            std::ifstream input(guestPath, std::ios::binary);
            Require(static_cast<bool>(input), "Cannot open WASI SDK guest");
            const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            auto guest = Take(runtime.Compile(bytes));
            auto cppProgram = Take(realm.CreateProgram());
            auto cppScope = Take(cppProgram.Services());
            Capture cppCapture;
            DefineCapture(cppScope, cppCapture);
            RequireResult(nexus::ArgumentsService::DefineProvider(cppScope,
                [](const nexus::RequestContext&) -> nexus::Result<std::vector<std::string>>
                {
                    return std::vector<std::string>{ "guest-app", "--mode", "safe" };
                }
            ));
            RequireResult(nexus::EnvironmentService::DefineProvider(cppScope,
                [](const nexus::RequestContext&) -> nexus::Result<nexus::WasiEnvironment>
                {
                    return nexus::WasiEnvironment{ { "APP_MODE", "safe" } };
                }
            ));
            std::string guestInput = "hello from host\n";
            std::size_t guestInputOffset = 0;
            RequireResult(nexus::StandardInputService::DefineProvider(cppScope,
                [&guestInput, &guestInputOffset](const nexus::RequestContext&, const std::uint32_t maxByteCount) -> nexus::Result<nexus::ServicePayload>
                {
                    const auto remaining = guestInput.size() - guestInputOffset;
                    const auto count = (std::min)(remaining, static_cast<std::size_t>(maxByteCount));
                    const auto chunk = guestInput.substr(guestInputOffset, count);
                    guestInputOffset += count;
                    return nexus::ServicePayload(chunk.begin(), chunk.end());
                }
            ));
            RequireResult(cppScope.SetCapability(nexus::StandardInputService::Id(), nexus::Capability::Granted,
                nexus::ServicePolicy{ { "stdin" }, 4, 100 }));
            const auto guestExitCode = Take(cppProgram.MainDomain().RunWasiCommand(guest));
            if (guestExitCode != 0)
            {
                throw std::runtime_error{
                    "Standard C++ guest exited with code " + std::to_string(guestExitCode)
                };
            }
            Require(guestInputOffset == guestInput.size(), "std::getline did not consume standard input");
            Require(cppCapture.stdoutText == "Hello from NexusWasm: 3\n", "std::cout did not reach provider");
            Require(cppCapture.stderrText == "stderr works\n", "std::cerr did not reach provider");
        }
    }
}

int main(const int argc, char** argv)
{
    try
    {
        RunTests(argc > 1 ? argv[1] : nullptr);
        RunServiceTests();
        std::cout << "WASI command and service tests passed.\n";
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
