#include "wasi/WasiMemory.hpp"

#include <algorithm>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

namespace
{
    using nexus::detail::WasiErrno;
    using nexus::detail::WasiMemory;

    void Require(const bool condition, const char* message)
    {
        if (!condition)
        {
            throw std::runtime_error{ message };
        }
    }

    void RunTests()
    {
        std::vector<std::uint8_t> data(65536, 0);
        WasiMemory memory{ data.data(), data.size() };
        nexus::ServicePayload bytes;

        Require(memory.WriteU32(0, 100), "First pointer");
        Require(memory.WriteU32(4, 3), "First length");
        Require(memory.WriteU32(8, 200), "Second pointer");
        Require(memory.WriteU32(12, 2), "Second length");
        data[100] = 0xff;
        data[101] = 0;
        data[102] = 'A';
        data[200] = 'B';
        data[201] = '\n';

        Require(memory.ReadIovecs(0, 2, 20, bytes) == WasiErrno::Success, "Valid scatter/gather");
        Require(bytes == nexus::ServicePayload({ 0xff, 0, 'A', 'B', '\n' }), "Binary payload");
        Require(memory.WriteU32(20, static_cast<std::uint32_t>(bytes.size())), "nwritten");
        std::uint32_t size = 0;
        Require(memory.ReadU32(20, size) && size == 5, "Little-endian count");

        Require(memory.ReadIovecs(65532, 1, 20, bytes) == WasiErrno::Fault, "Truncated iovec");
        Require(memory.ReadIovecs(0, 2, 65533, bytes) == WasiErrno::Fault, "Truncated output pointer");
        Require(memory.ReadIovecs(0xffffffffu, 1, 20, bytes) == WasiErrno::Fault, "Wrapped iovec table");
        Require(memory.ReadIovecs(0, 0xffffffffu, 20, bytes) == WasiErrno::TooBig, "Iovec count cap");
        Require(memory.WriteU32(8, 65535) && memory.WriteU32(12, 2), "Invalid second iovec");
        Require(memory.ReadIovecs(0, 2, 20, bytes) == WasiErrno::Fault && bytes.empty(), "Atomic validation");
        Require(memory.WriteU32(12, 0), "Zero length");
        Require(memory.WriteU32(8, 0xffffffffu), "Unused pointer");
        Require(memory.ReadIovecs(0, 2, 20, bytes) == WasiErrno::Success && bytes.size() == 3, "Zero length range");
        Require(memory.ReadIovecs(0xffffffffu, 0, 20, bytes) == WasiErrno::Success && bytes.empty(), "Zero iovecs");
        Require(!memory.Contains(0xffffffffffffffffull, 2), "64-bit offset overflow");

        // Read-side iovecs are validated and snapshotted before a host provider runs.
        Require(memory.WriteU32(24, 300) && memory.WriteU32(28, 3), "Read iovec descriptor");
        Require(memory.WriteU32(32, 400) && memory.WriteU32(36, 5), "Second read iovec descriptor");
        std::vector<nexus::detail::WasiIovec> writable;
        std::uint32_t writableCapacity = 0;
        Require(memory.GetWritableIovecs(24, 2, 44, writable, writableCapacity) == WasiErrno::Success,
            "Writable iovec validation");
        Require(writableCapacity == 8 && writable.size() == 2, "Writable iovec capacity");
        const nexus::ServicePayload inputBytes{ 'h', 'e', 'l', 'l', 'o' };
        Require(memory.WriteIovecs(writable, 44, inputBytes), "Scatter input payload");
        Require(data[300] == 'h' && data[301] == 'e' && data[302] == 'l', "First input iovec");
        Require(data[400] == 'l' && data[401] == 'o', "Second input iovec");
        Require(memory.ReadU32(44, size) && size == 5, "nread count");
        Require(memory.GetWritableIovecs(65532, 1, 44, writable, writableCapacity) == WasiErrno::Fault,
            "Invalid iovec table accepted");
        Require(memory.WriteU32(24, 65535) && memory.WriteU32(28, 2), "Invalid input destination");
        Require(memory.GetWritableIovecs(24, 1, 44, writable, writableCapacity) == WasiErrno::Fault,
            "Out-of-bounds input destination accepted");
        Require(memory.GetWritableIovecs(24, 1, 65535, writable, writableCapacity) == WasiErrno::Fault,
            "Invalid nread pointer accepted");
        Require(memory.WriteU32(24, 300) && memory.WriteU32(28, 3), "Restore read iovec");
        Require(memory.GetWritableIovecs(24, 1, 44, writable, writableCapacity) == WasiErrno::Success,
            "Restore valid read iovec");
        Require(!memory.WriteIovecs(writable, 44, nexus::ServicePayload{ 1, 2, 3, 4 }),
            "Input payload larger than iovec capacity accepted");

        Require(memory.WriteFdstat(32), "fdstat");
        Require(data[32] == 2 && data[40] == 0x40, "fdstat ABI layout");
        Require(std::all_of(data.begin() + 41, data.begin() + 56, [](const auto value) { return value == 0; }), "Zero fdstat padding and rights");
        Require(memory.WriteFdstat(64, true), "stdin fdstat");
        Require(data[64] == 2 && data[72] == 0x02, "stdin exposes FD_READ right");
        Require(!memory.WriteFdstat(65520), "Truncated fdstat");

        Require(memory.WriteU64(64, 0x0102030405060708ull), "Write little-endian u64");
        Require(data[64] == 0x08 && data[71] == 0x01, "u64 byte order");
        const std::vector<std::string> strings{ "alpha", "beta" };
        std::uint32_t stringCount = 0;
        std::uint32_t stringBytes = 0;
        Require(memory.GetStringVectorSizes(strings, stringCount, stringBytes), "String vector sizes");
        Require(stringCount == 2 && stringBytes == 11, "String vector size values");
        Require(memory.WriteStringVector(128, 160, strings), "Write argv-style string vector");
        std::uint32_t firstPointer = 0;
        std::uint32_t secondPointer = 0;
        Require(memory.ReadU32(128, firstPointer) && memory.ReadU32(132, secondPointer), "Read string pointers");
        Require(firstPointer == 160 && secondPointer == 166, "String pointer offsets");
        Require(data[160] == 'a' && data[164] == 'a' && data[165] == 0, "First string and terminator");
        Require(data[166] == 'b' && data[169] == 'a' && data[170] == 0, "Second string and terminator");
        Require(!memory.WriteStringVector(160, 164, strings), "Overlapping pointer and string buffers accepted");
        Require(!memory.WriteStringVector(65532, 65534, strings), "Out-of-bounds string vector accepted");
        Require(!memory.GetStringVectorSizes({ std::string{ "bad\0value", 9 } }, stringCount, stringBytes), "Embedded NUL accepted");

        std::vector<std::uint8_t> large(nexus::detail::WasiMaxWriteBytes + 64, 0);
        WasiMemory largeMemory{ large.data(), large.size() };
        Require(largeMemory.WriteU32(0, 32) && largeMemory.WriteU32(4, static_cast<std::uint32_t>(nexus::detail::WasiMaxWriteBytes + 1)), "Oversize payload");
        Require(largeMemory.ReadIovecs(0, 1, 16, bytes) == WasiErrno::TooBig && bytes.empty(), "Payload cap before copy");
        Require(largeMemory.WriteU32(4, static_cast<std::uint32_t>(nexus::detail::WasiMaxWriteBytes)), "Exact cap");
        Require(largeMemory.ReadIovecs(0, 1, 16, bytes) == WasiErrno::Success && bytes.size() == nexus::detail::WasiMaxWriteBytes, "Exact cap accepted");
        Require(!WasiMemory(nullptr, 0).Contains(0, 1), "Empty memory");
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

    void RunOutputTests()
    {
        using nexus::OutputService;
        using nexus::OutputStream;
        const auto service = OutputService::Id();
        const auto frontend = OutputService::WasiPreview1Frontend();
        auto root = Take(nexus::ServiceScope::CreateRoot());
        RequireResult(OutputService::Register(root));
        auto realm = Take(root.CreateChild());
        auto program = Take(realm.CreateChild());
        auto instance = Take(program.CreateChild());

        std::size_t rootCalls = 0;
        RequireResult(OutputService::DefineProvider(root,
            [&rootCalls](const nexus::RequestContext&, OutputStream, const nexus::ServicePayload&) -> nexus::Result<void>
            {
                ++rootCalls;
                return {};
            }
        ));

        auto denied = OutputService::Write(instance, frontend, OutputStream::Stdout, { 0xff, 0 });
        Require(!denied && denied.GetError().Code() == nexus::ErrorCode::ServiceCapabilityDenied, "Provider alone granted authority");
        Require(rootCalls == 0, "Denied dispatch reached provider");
        RequireResult(root.SetCapability(service, nexus::Capability::Granted, nexus::ServicePolicy{ { "stdout", "stderr" }, 8, 10 }));
        RequireResult(OutputService::Write(instance, frontend, OutputStream::Stdout, { 0xff, 0 }));
        Require(rootCalls == 1, "Root provider not called");

        auto other = Take(realm.CreateChild());
        auto otherInstance = Take(other.CreateChild());
        std::size_t otherCalls = 0;
        RequireResult(other.SetCapability(service, nexus::Capability::Granted, nexus::ServicePolicy{ { "stderr" }, 3, 1 }));
        RequireResult(OutputService::DefineProvider(other,
            [&otherCalls, &otherInstance, &other](const nexus::RequestContext& context, const OutputStream stream, const nexus::ServicePayload& bytes) -> nexus::Result<void>
            {
                Require(stream == OutputStream::Stderr, "Stream identity");
                Require(bytes == nexus::ServicePayload({ 0, 0xff, 0x7f }), "Binary bytes");
                Require(context.origin == Take(otherInstance.Identity()), "Instance context");
                Require(context.provider == Take(other.Identity()), "Provider scope");
                Require(context.accounts.size() == 4, "Ancestor accounts");
                ++otherCalls;
                return {};
            }
        ));
        auto stdoutDenied = OutputService::Write(otherInstance, frontend, OutputStream::Stdout, {});
        Require(!stdoutDenied && stdoutDenied.GetError().Code() == nexus::ErrorCode::ServicePolicyDenied, "Operation policy");
        auto sizeDenied = OutputService::Write(otherInstance, frontend, OutputStream::Stderr, { 1, 2, 3, 4 });
        Require(!sizeDenied && sizeDenied.GetError().Code() == nexus::ErrorCode::ServicePolicyDenied, "Byte policy");
        RequireResult(OutputService::Write(otherInstance, frontend, OutputStream::Stderr, { 0, 0xff, 0x7f }));
        auto exhausted = OutputService::Write(otherInstance, frontend, OutputStream::Stderr, {});
        Require(!exhausted && exhausted.GetError().Code() == nexus::ErrorCode::ServiceQuotaExceeded, "Quota enforcement");
        Require(otherCalls == 1 && rootCalls == 1, "Nearest provider selection");
        Require(Take(root.GetResourceAccount(service)).usedCalls == 2, "Root accounting");

        auto wrong = OutputService::Write(instance, frontend, static_cast<OutputStream>(99), {});
        Require(!wrong && wrong.GetError().Code() == nexus::ErrorCode::InvalidServiceRequest, "Invalid stream accepted");
        auto failing = Take(realm.CreateChild());
        auto failingInstance = Take(failing.CreateChild());
        RequireResult(OutputService::DefineProvider(failing,
            [](const nexus::RequestContext&, OutputStream, const nexus::ServicePayload&) -> nexus::Result<void>
            {
                throw std::runtime_error{ "Provider failure" };
            }
        ));
        auto failure = OutputService::Write(failingInstance, frontend, OutputStream::Stderr, {});
        Require(!failure && failure.GetError().Code() == nexus::ErrorCode::ServiceProviderFailed, "Provider exception escaped");

        auto malformed = Take(realm.CreateChild());
        auto malformedInstance = Take(malformed.CreateChild());
        RequireResult(malformed.DefineProvider(service, OutputService::Version(),
            [](const nexus::RequestContext&, const nexus::ServicePayload&) -> nexus::Result<nexus::ServicePayload>
            {
                return nexus::ServicePayload{ 1 };
            }
        ));
        auto response = OutputService::Write(malformedInstance, frontend, OutputStream::Stdout, {});
        Require(!response && response.GetError().Code() == nexus::ErrorCode::ServiceProviderFailed, "Invalid provider response accepted");
    }

}

int main()
{
    try
    {
        RunTests();
        RunOutputTests();
        std::cout << "WASI guest-memory and OutputService tests passed.\n";
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
