#pragma once

#ifndef NEXUSWASM_PROGRAM_HEADER
#define NEXUSWASM_PROGRAM_HEADER

#include <memory>
#include <string_view>

#include <nexuswasm/ExecutionDomain.hpp>
#include <nexuswasm/Export.hpp>
#include <nexuswasm/Instance.hpp>
#include <nexuswasm/Module.hpp>
#include <nexuswasm/ProgramInterop.hpp>
#include <nexuswasm/Result.hpp>
#include <nexuswasm/Service.hpp>

namespace nexus
{
    namespace detail
    {
        struct RealmState;
        class  ModuleGraph;
    }

    class Realm;

    class NEXUSWASM_API Program final
    {
    public:
        Program(const Program&) = delete;
        Program& operator=(const Program&) = delete;

        Program(Program&&) noexcept;
        Program& operator=(Program&&) noexcept;

        ~Program();

        [[nodiscard]]
        Result<ServiceScope> Services() const;

        [[nodiscard]]
        Result<ProgramIdentity> Identity() const;

        // Explicit receiver-side export and caller allowlist. Publishing
        // does not establish an outbound binding.
        [[nodiscard]]
        Result<void> PublishEndpoint(
            EndpointContract             contract,
            std::vector<ProgramIdentity> allowedCallers,
            EndpointHandler              handler,
            EndpointPolicy               policy = {}
        );

        [[nodiscard]]
        Result<void> PublishAsyncEndpoint(
            EndpointContract             contract,
            std::vector<ProgramIdentity> allowedCallers,
            AsyncEndpointHandler         handler,
            EndpointPolicy               policy = {}
        );

        // Expose an actual Wasm scalar export owned by this Program. The
        // Instance handle is consumed; its Store is never shared with callers.
        [[nodiscard]]
        Result<void> PublishExport(
            EndpointContract             contract,
            std::vector<ProgramIdentity> allowedCallers,
            Instance                     instance,
            std::string_view             exportName,
            EndpointPolicy               policy = {}
        );

        [[nodiscard]]
        Result<ProgramLink> BindEndpoint(
            const ProgramIdentity&  target,
            const EndpointContract& contract,
            EndpointPolicy          policy = {}
        );

        // Install a pinned core-Wasm import in the caller's MainDomain.
        // Zero timeout means no deadline; nonzero is cooperative milliseconds.
        [[nodiscard]]
        Result<void> DefineInteropImport(
            std::string_view   module,
            std::string_view   name,
            const ProgramLink& link,
            std::uint32_t      timeoutMilliseconds = 0
        );

        [[nodiscard]]
        ExecutionDomain& MainDomain() noexcept;

        [[nodiscard]]
        const ExecutionDomain& MainDomain() const noexcept;

        [[nodiscard]]
        Result<void> AddModule(
            std::string_view moduleNamespace,
            const Module&    module
        );

        [[nodiscard]]
        Result<void> Instantiate();

        [[nodiscard]]
        Result<Instance> GetInstance(std::string_view moduleNamespace) const;

    private:
        std::shared_ptr<detail::RealmState> m_pRealm;

        ExecutionDomain m_cMainDomain;

        std::unique_ptr<detail::ModuleGraph>         m_pModuleGraph;
        std::shared_ptr<detail::InteropProgramState> m_pInterop;

        Program(
            std::shared_ptr<detail::RealmState> realmState,
            ExecutionDomain                     mainDomain
        );

        friend class Realm;
    };
}

#endif
