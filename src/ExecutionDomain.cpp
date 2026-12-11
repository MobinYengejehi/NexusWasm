#include <nexuswasm/ExecutionDomain.hpp>

#include <memory>
#include <utility>

#include "execution/StoreExecutionState.hpp"

#include "wasmtime/WasmtimeError.hpp"
#include "wasmtime/WasmtimeState.hpp"

namespace nexus
{
    ExecutionDomain::ExecutionDomain(std::shared_ptr<detail::ExecutionDomainState> state) noexcept:
        m_pState{ std::move(state) }
    {}

    ExecutionDomain::~ExecutionDomain() = default;

    ExecutionDomain::ExecutionDomain(ExecutionDomain&&) noexcept = default;
    ExecutionDomain& ExecutionDomain::operator=(ExecutionDomain&&) noexcept = default;

    Result<ExecutionDomain> ExecutionDomain::Create(
        std::shared_ptr<detail::EngineState> engine,
        ServiceScope                         services
    )
    {
        if (!engine)
        {
            return Error{
                ErrorCode::InvalidState,
                "ExecutionDomain received no EngineState."
            };
        }

        detail::StorePtr store{ wasmtime_store_new(engine->engine.get(), nullptr, nullptr) };
        if (!store)
        {
            return Error{
                ErrorCode::ExecutionDomainCreationFailed,
                "Failed to create Wasmtime Store."
            };
        }

        detail::LinkerPtr linker{ wasmtime_linker_new(engine->engine.get()) };
        if (!linker)
        {
            return Error{
                ErrorCode::ExecutionDomainCreationFailed,
                "Failed to create Wasmtime Linker."
            };
        }

        wasmtime_linker_allow_shadowing(linker.get(), false);

        auto state = std::make_shared<detail::ExecutionDomainState>(
            std::move(engine),
            std::move(services),
            std::move(store),
            std::move(linker)
        );

        return ExecutionDomain{ std::move(state) };
    }

    Result<Instance> ExecutionDomain::Instantiate(const Module& module)
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "ExecutionDomain is in a moved-from state."
            };
        }

        if (!module.m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "Module is in a moved-from state."
            };
        }

        if (module.m_pState->engine.get() != m_pState->engine.get())
        {
            return Error{
                ErrorCode::RuntimeMismatch,
                "Module belongs to another Runtime."
            };
        }

        auto leaseResult = m_pState->executionState.Acquire(
            detail::StoreExecutionOperation::SynchronousExecution,
            "module instantiation"
        );
        if (!leaseResult)
        {
            return leaseResult.GetError();
        }

        auto executionLease = std::move(leaseResult).Value();

        if (m_pState->UsesAsyncHostFunction(module.m_pState->metadata))
        {
            return Error{
                ErrorCode::StoreRequiresAsync,
                "Module imports a Wasmtime-native "
                "asynchronous host function and must "
                "be instantiated with InstantiateAsync()."
            };
        }

        auto services = m_pState->services.CreateChild();
        if (!services)
        {
            return services.GetError();
        }

        wasmtime_context_t* context = wasmtime_store_context(m_pState->store.get());

        wasmtime_instance_t rawInstance{};
        wasm_trap_t*        trap = nullptr;
        wasmtime_error_t*   error = wasmtime_linker_instantiate(
            m_pState->linker.get(),
            context,
            module.m_pState->module.get(),
            &rawInstance,
            &trap
        );

        if (error != nullptr)
        {
            return Error{
                ErrorCode::InstantiationFailed,
                detail::TakeWasmtimeError(error)
            };
        }
        if (trap != nullptr)
        {
            return Error{
                ErrorCode::Trap,
                detail::TakeWasmtimeTrap(trap)
            };
        }

        auto state = std::make_unique<detail::InstanceState>(m_pState, rawInstance, std::move(services).Value());

        return Instance{ std::move(state) };
    }
}
