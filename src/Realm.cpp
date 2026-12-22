#include <nexuswasm/Realm.hpp>

#include <utility>

#include "wasmtime/WasmtimeState.hpp"

namespace nexus
{
    Realm::Realm(std::shared_ptr<detail::RealmState> state) noexcept:
        m_pState(state)
    {}

    Realm::~Realm() = default;

    Realm::Realm(Realm&&) noexcept = default;
    Realm& Realm::operator=(Realm&&) noexcept = default;

    Result<std::vector<ProgramIdentity>> Realm::DiscoverPrograms() const
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Realm is in a moved-from state."
            };
        }

        return m_pState->interop->DiscoverPrograms();
    }

    Result<std::vector<EndpointInfo>> Realm::DiscoverEndpoints() const
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Realm is in a moved-from state."
            };
        }

        return m_pState->interop->DiscoverEndpoints();
    }

    Result<Program> Realm::CreateProgram() const
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Realm is in a moved-from state."
            };
        }

        auto services = m_pState->services.CreateChild();
        if (!services)
        {
            return services.GetError();
        }

        auto domainResult = ExecutionDomain::Create(m_pState->engine, std::move(services).Value());
        if (!domainResult)
        {
            return domainResult.GetError();
        }

        return Program{
            m_pState,
            std::move(domainResult).Value()
        };
    }
}
