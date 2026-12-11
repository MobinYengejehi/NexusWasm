#include <nexuswasm/Runtime.hpp>
#include <nexuswasm/Realm.hpp>
#include <nexuswasm/Program.hpp>
#include <nexuswasm/Instance.hpp>

#include "wasmtime/WasmtimeState.hpp"

namespace nexus
{
    Result<ServiceScope> Runtime::Services() const
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Runtime is in a moved-from state."
            };
        }

        return m_cServices;
    }

    Result<ServiceScope> Realm::Services() const
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Realm is in a moved-from state."
            };
        }

        return m_pState->services;
    }

    Result<ServiceScope> Program::Services() const
    {
        if (!m_pRealm || !m_cMainDomain.m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Program or its MainDomain is in a moved-from state."
            };
        }

        return m_cMainDomain.m_pState->services;
    }

    Result<ServiceScope> Instance::Services() const
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Instance is in a moved-from state."
            };
        }

        if (m_pState->domain.expired())
        {
            return Error{
                ErrorCode::InvalidState,
                "The owning Program or ExecutionDomain has been destroyed."
            };
        }

        return m_pState->services;
    }
}
