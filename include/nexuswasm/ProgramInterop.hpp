#pragma once

#ifndef NEXUSWASM_PROGRAM_INTEROP_HEADER
#define NEXUSWASM_PROGRAM_INTEROP_HEADER

#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nexuswasm/AsyncHostFunction.hpp>
#include <nexuswasm/Export.hpp>
#include <nexuswasm/Service.hpp>

namespace nexus
{
    namespace detail
    {
        struct InteropProgramState;
        struct InteropBindingState;
        struct InteropCallState;
        class  InteropRouter;
    }

    class Program;

    // All interop and participating Store operations within a Realm require
    // serialized logical ownership by the host; concurrent OS-thread access
    // within that Realm is unsupported. Do not detach a Program's MainDomain
    // while publishing or using its endpoints/imports.
    //
    // Host-only identity. It is not a guest token, and cannot be fabricated
    // from a numeric ID. Copies do not keep a Program alive.
    class NEXUSWASM_API ProgramIdentity final
    {
    public:
        ProgramIdentity() noexcept = default;

        [[nodiscard]]
        bool operator==(const ProgramIdentity& other) const noexcept;

        [[nodiscard]]
        bool IsAlive() const noexcept;

    private:
        std::weak_ptr<detail::InteropProgramState> m_pState;

        explicit ProgramIdentity(const std::shared_ptr<detail::InteropProgramState>& state) noexcept:
            m_pState{ state }
        {}

        friend class Program;
        friend class detail::InteropRouter;
    };

    // Exact, versioned scalar contract. No pointers, Wasmtime handles or
    // guest-native struct layouts. At most 64 parameters and one result.
    struct EndpointContract final
    {
        std::string                name;
        std::uint32_t              version;
        std::vector<HostValueKind> parameters;
        HostValueKind              result;
    };

    struct EndpointPolicy final
    {
        std::uint64_t maxCalls = (std::numeric_limits<std::uint64_t>::max)();
        std::size_t   maxRequestBytes = 512;
        std::size_t   maxResponseBytes = 8;
    };

    struct EndpointInfo final
    {
        ProgramIdentity  owner;
        EndpointContract contract;
    };

    using EndpointHandler = std::function<Result<HostValue>(const std::vector<HostValue>&)>;
    using AsyncEndpointHandler = AsyncHostFunction;
    using InteropDeadline = std::optional<std::chrono::steady_clock::time_point>;

    // Each direction is accounted at Program, Realm and Runtime. Bytes count
    // scalar request + declared response width, not C++ object overhead.
    class NEXUSWASM_API InteropResources final
    {
    public:
        [[nodiscard]]
        static ResourceId OutboundCalls();

        [[nodiscard]]
        static ResourceId InboundCalls();

        [[nodiscard]]
        static ResourceId OutboundBytes();

        [[nodiscard]]
        static ResourceId InboundBytes();
    };

    // Single-owner, explicitly polled operation. Destruction cancels pending
    // work. Deadlines are cooperative (checked between polls).
    class NEXUSWASM_API ProgramCall final
    {
    public:
        ProgramCall(const ProgramCall&) = delete;
        ProgramCall& operator=(const ProgramCall&) = delete;

        ProgramCall(ProgramCall&&) noexcept;
        ProgramCall& operator=(ProgramCall&&) noexcept;

        ~ProgramCall();

        [[nodiscard]]
        Result<AsyncPollStatus> Poll();

        [[nodiscard]]
        Result<HostValue> TakeResult();

        void Cancel() noexcept;

    private:
        std::unique_ptr<detail::InteropCallState> m_pState;

        explicit ProgramCall(std::unique_ptr<detail::InteropCallState> state) noexcept;

        friend class ProgramLink;
    };

    // Host-created outbound authority, pinned to a single live export and
    // caller. Copies share the same call budget. Neither Program is retained.
    class NEXUSWASM_API ProgramLink final
    {
    public:
        ProgramLink() noexcept = default;

        [[nodiscard]]
        Result<HostValue> Call(std::vector<HostValue> arguments) const;

        [[nodiscard]]
        Result<ProgramCall> CallAsync(
            std::vector<HostValue> arguments,
            InteropDeadline        deadline = std::nullopt
        ) const;

    private:
        std::weak_ptr<detail::InteropBindingState> m_pState;

        explicit ProgramLink(const std::shared_ptr<detail::InteropBindingState>& state) noexcept:
            m_pState{ state }
        {}

        friend class Program;
        friend class detail::InteropRouter;
    };
}

#endif
