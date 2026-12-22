#include <nexuswasm/Program.hpp>

#include <utility>

#include "interop/InteropRouter.hpp"
#include "wasmtime/WasmtimeState.hpp"

namespace nexus
{
    namespace
    {
        Error Closed()
        {
            return Error{
                ErrorCode::InteropProgramClosed,
                "Program is closed or moved-from."
            };
        }

        Result<detail::ScalarKind> ToScalarKind(const HostValueKind kind)
        {
            switch (kind)
            {
            case HostValueKind::I32:
                return detail::ScalarKind::I32;
            case HostValueKind::I64:
                return detail::ScalarKind::I64;
            case HostValueKind::F32:
                return detail::ScalarKind::F32;
            case HostValueKind::F64:
                return detail::ScalarKind::F64;
            }

            return Error{
                ErrorCode::InteropInvalidContract,
                "Invalid scalar type."
            };
        }

        std::vector<detail::ScalarValue> Pack(const std::vector<HostValue>& arguments)
        {
            std::vector<detail::ScalarValue> values;
            values.reserve(arguments.size());

            for (const auto& value : arguments)
            {
                values.push_back(std::visit(
                    [](const auto scalar)
                    {
                        return detail::PackScalar(scalar);
                    },
                    value
                ));
            }

            return values;
        }

        Result<HostValue> Unpack(Result<detail::ScalarValue> value)
        {
            if (!value)
            {
                return value.GetError();
            }

            const auto& scalar = value.Value();
            switch (scalar.kind)
            {
            case detail::ScalarKind::I32:
                return HostValue{ scalar.i32 };
            case detail::ScalarKind::I64:
                return HostValue{ scalar.i64 };
            case detail::ScalarKind::F32:
                return HostValue{ scalar.f32 };
            case detail::ScalarKind::F64:
                return HostValue{ scalar.f64 };
            }

            return Error{
                ErrorCode::InteropContractMismatch,
                "Invalid scalar result."
            };
        }

        Result<std::vector<HostValue>> OneResult(Result<HostValue> result)
        {
            if (!result)
            {
                return result.GetError();
            }
            return std::vector<HostValue>{ std::move(result).Value() };
        }
    }

    Result<ProgramIdentity> Program::Identity() const
    {
        if (!m_pInterop || !m_pInterop->alive || !m_cMainDomain.m_pState)
        {
            return Closed();
        }

        return ProgramIdentity{ m_pInterop };
    }

    Result<void> Program::PublishEndpoint(
        EndpointContract             contract,
        std::vector<ProgramIdentity> allowedCallers,
        EndpointHandler              handler,
        EndpointPolicy               policy
    )
    {
        if (!Identity())
        {
            return Closed();
        }

        return m_pRealm->interop->Publish(
            m_pInterop,
            std::move(contract),
            std::move(allowedCallers),
            policy,
            std::move(handler),
            {}
        );
    }

    Result<void> Program::PublishAsyncEndpoint(
        EndpointContract             contract,
        std::vector<ProgramIdentity> allowedCallers,
        AsyncEndpointHandler         handler,
        EndpointPolicy               policy
    )
    {
        if (!Identity())
        {
            return Closed();
        }

        return m_pRealm->interop->Publish(
            m_pInterop,
            std::move(contract),
            std::move(allowedCallers),
            policy,
            {},
            std::move(handler)
        );
    }

    Result<void> Program::PublishExport(
        EndpointContract             contract,
        std::vector<ProgramIdentity> allowedCallers,
        Instance                     instance,
        const std::string_view       exportName,
        EndpointPolicy               policy
    )
    {
        if (!Identity())
        {
            return Closed();
        }
        if (!instance.m_pState || instance.m_pState->domain.lock() != m_cMainDomain.m_pState)
        {
            return Error{
                ErrorCode::InteropCapabilityDenied,
                "Export instance is not owned by this Program."
            };
        }
        if (contract.parameters.size() > 64 || exportName.empty() || exportName.size() > 128)
        {
            return Error{
                ErrorCode::InteropInvalidContract,
                "Invalid scalar export contract."
            };
        }

        auto resultKind = ToScalarKind(contract.result);
        if (!resultKind)
        {
            return resultKind.GetError();
        }

        std::vector<detail::ScalarValue> shape;
        shape.reserve(contract.parameters.size());

        for (const auto parameter : contract.parameters)
        {
            auto kind = ToScalarKind(parameter);
            if (!kind)
            {
                return kind.GetError();
            }

            detail::ScalarValue value{};
            value.kind = kind.Value();

            shape.push_back(value);
        }

        auto valid = instance.ValidateScalarExport(exportName, shape.data(), shape.size(), resultKind.Value());
        if (!valid)
        {
            return valid.GetError();
        }

        auto       target = std::make_shared<Instance>(std::move(instance));
        const auto name = std::string{ exportName };
        const auto kind = resultKind.Value();

        // The moved Instance owns only a weak Store reference. Starting a
        // native async call retains that Store for the operation's lifetime.
        EndpointHandler sync = [target, name, kind](const std::vector<HostValue>& arguments)
        {
            const auto values = Pack(arguments);
            return Unpack(target->CallScalar(name, values.data(), values.size(), kind));
        };

        AsyncEndpointHandler async = [target, name, kind](const std::vector<HostValue>& arguments) -> Result<AsyncHostOperation>
        {
            const auto values = Pack(arguments);
            auto       started = target->CallScalarAsync(name, values.data(), values.size(), kind);
            if (!started)
            {
                return started.GetError();
            }

            auto call = std::move(started).Value();

            return AsyncHostOperation{
                [call] {
                    return detail::PollAsyncCall(call);
                },
                [call] {
                    return OneResult(Unpack(detail::TakeAsyncCallResult(call)));
                }
            };
        };

        return m_pRealm->interop->Publish(
            m_pInterop,
            std::move(contract),
            std::move(allowedCallers),
            policy,
            std::move(sync),
            std::move(async)
        );
    }

    Result<ProgramLink> Program::BindEndpoint(
        const ProgramIdentity&  target,
        const EndpointContract& contract,
        EndpointPolicy          policy
    )
    {
        if (!Identity())
        {
            return Closed();
        }

        return m_pRealm->interop->Bind(m_pInterop, target, contract, policy);
    }

    Result<void> Program::DefineInteropImport(
        const std::string_view module,
        const std::string_view name,
        const ProgramLink&     link,
        const std::uint32_t    timeoutMilliseconds
    )
    {
        if (!Identity())
        {
            return Closed();
        }

        auto contract = detail::InteropRouter::GetImportContract(m_pInterop, link);
        if (!contract)
        {
            return contract.GetError();
        }

        const AsyncHostFunctionSignature signature{ contract.Value().parameters, { contract.Value().result } };

        return m_cMainDomain.DefineAsyncFunction(
            module,
            name,
            signature,
            [link, timeoutMilliseconds](const std::vector<HostValue>& arguments) -> Result<AsyncHostOperation>
            {
                InteropDeadline deadline;
                if (timeoutMilliseconds != 0)
                {
                    deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{ timeoutMilliseconds };
                }

                auto started = link.CallAsync(arguments, deadline);
                if (!started)
                {
                    return started.GetError();
                }

                auto call = std::make_shared<ProgramCall>(std::move(started).Value());

                // Continuation finalization drops the ProgramCall, cancelling
                // pending native callee work and releasing both accounts.
                return AsyncHostOperation{
                    [call] {
                        return call->Poll();
                    },
                    [call] {
                        return OneResult(call->TakeResult());
                    }
                };
            }
        );
    }
}
