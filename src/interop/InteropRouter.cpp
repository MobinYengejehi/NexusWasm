#include "InteropRouter.hpp"

#include <algorithm>
#include <exception>
#include <utility>

namespace nexus::detail
{
    namespace
    {
        Error Invalid(const char* message)
        {
            return Error{
                ErrorCode::InteropInvalidContract,
                message
            };
        }

        Error Stale()
        {
            return Error{
                ErrorCode::InteropProgramClosed,
                "Interop Program or endpoint is no longer live."
            };
        }

        Error Denied()
        {
            return Error{
                ErrorCode::InteropCapabilityDenied,
                "Interop endpoint authority is not granted."
            };
        }

        std::size_t Width(HostValueKind kind) noexcept
        {
            switch (kind)
            {
            case HostValueKind::I32:
            case HostValueKind::F32:
                return 4;
            case HostValueKind::I64:
            case HostValueKind::F64:
                return 8;
            }

            return 0;
        }

        bool Matches(HostValueKind kind, const HostValue& value) noexcept
        {
            switch (kind)
            {
            case HostValueKind::I32:
                return std::holds_alternative<std::int32_t>(value);
            case HostValueKind::I64:
                return std::holds_alternative<std::int64_t>(value);
            case HostValueKind::F32:
                return std::holds_alternative<float>(value);
            case HostValueKind::F64:
                return std::holds_alternative<double>(value);
            }

            return false;
        }

        bool ValidContract(const EndpointContract& contract)
        {
            return (
                !contract.name.empty() && contract.name.size() <= 128 &&
                std::all_of(
                    contract.name.begin(),
                    contract.name.end(),
                    [](const char c)
                    {
                        return (
                            (c >= 'a' && c <= 'z') ||
                            (c >= 'A' && c <= 'Z') ||
                            (c >= '0' && c <= '9') ||
                            c == '.' || c == '_' || c == '-' || c == ':'
                        );
                    }
                ) &&
                contract.version != 0 && contract.parameters.size() <= 64 &&
                Width(contract.result) != 0 &&
                std::all_of(
                    contract.parameters.begin(),
                    contract.parameters.end(),
                    [](HostValueKind kind)
                    {
                        return Width(kind) != 0;
                    }
                )
            );
        }

        bool SameKey(const EndpointContract& a, const EndpointContract& b)
        {
            return a.name == b.name && a.version == b.version;
        }

        bool Alive(const std::shared_ptr<InteropProgramState>& state) noexcept
        {
            return state && state->alive;
        }

        bool Expired(const InteropDeadline& deadline) noexcept
        {
            return deadline && std::chrono::steady_clock::now() >= *deadline;
        }
    }

    struct InteropEndpointState final
    {
        EndpointContract             contract;
        std::vector<ProgramIdentity> allowedCallers;
        EndpointPolicy               policy;
        EndpointHandler              handler;
        AsyncEndpointHandler         asyncHandler;
        std::uint64_t                usedCalls = 0;
    };

    struct InteropBindingState final
    {
        std::weak_ptr<InteropProgramState>  caller;
        std::weak_ptr<InteropProgramState>  target;
        std::weak_ptr<InteropEndpointState> endpoint;

        EndpointPolicy policy;
        std::uint64_t  usedCalls = 0;
    };

    struct InteropCallState final
    {
        std::weak_ptr<InteropProgramState>    caller;
        std::weak_ptr<InteropProgramState>    target;
        std::shared_ptr<InteropEndpointState> endpoint;

        std::vector<HostValue> arguments;

        InteropDeadline deadline;

        std::vector<ResourceReservation> leases;

        std::optional<AsyncHostOperation> operation;
        std::optional<Result<HostValue>>  outcome;

        bool started = false;
        bool admitted = false;
        bool polling = false;
        bool cancelled = false;
        bool taken = false;

        ~InteropCallState()
        {
            Release();
        }

        void Release() noexcept
        {
            // Release the native future/Store lease before permitting a new
            // call to the same Program. Keep both parties busy during cleanup.
            operation.reset();

            std::vector<HostValue>{}.swap(arguments);

            leases.clear();

            if (admitted)
            {
                if (auto state = caller.lock())
                {
                    state->busy = false;
                }
                if (auto state = target.lock())
                {
                    state->busy = false;
                }

                admitted = false;
            }

            endpoint.reset();
        }

        void Complete(Result<HostValue> result)
        {
            outcome.emplace(std::move(result));
            Release();
        }

        bool CheckLive()
        {
            if (cancelled)
            {
                Complete(Error{
                    ErrorCode::InteropCancelled,
                    "Interop call cancelled."
                });
                return false;
            }
            if (!Alive(caller.lock()) || !Alive(target.lock()))
            {
                Complete(Stale());
                return false;
            }
            if (Expired(deadline))
            {
                Complete(Error{
                    ErrorCode::InteropDeadlineExceeded,
                    "Interop deadline exceeded."
                });
                return false;
            }

            return true;
        }

        void CompleteValue(Result<HostValue> result)
        {
            if (!CheckLive())
            {
                return;
            }

            if (result && !Matches(endpoint->contract.result, result.Value()))
            {
                Complete(Error{
                    ErrorCode::InteropContractMismatch,
                    "Interop result type mismatch."
                });
                return;
            }

            Complete(std::move(result));
        }
    };

    std::shared_ptr<InteropProgramState> InteropRouter::CreateProgram(ServiceScope services)
    {
        Prune();

        auto state = std::make_shared<InteropProgramState>();
        state->services = std::move(services);
        state->router = shared_from_this();

        m_vPrograms.push_back(state);

        return state;
    }

    void InteropRouter::Close(const std::shared_ptr<InteropProgramState>& program) noexcept
    {
        if (program)
        {
            program->alive = false;
        }
    }

    void InteropRouter::Prune()
    {
        m_vPrograms.erase(
            std::remove_if(
                m_vPrograms.begin(),
                m_vPrograms.end(),
                [](const auto& state)
                {
                    return !Alive(state.lock());
                }
            ),
            m_vPrograms.end()
        );
    }

    Result<std::vector<ProgramIdentity>> InteropRouter::DiscoverPrograms()
    {
        Prune();

        std::vector<ProgramIdentity> result;
        for (const auto& entry : m_vPrograms)
        {
            auto state = entry.lock();
            if (Alive(state))
            {
                result.push_back(ProgramIdentity{ state });
            }
        }

        return result;
    }

    Result<std::vector<EndpointInfo>> InteropRouter::DiscoverEndpoints()
    {
        Prune();

        std::vector<EndpointInfo> result;
        for (const auto& entry : m_vPrograms)
        {
            auto state = entry.lock();
            if (!Alive(state))
            {
                continue;
            }

            for (const auto& endpoint : state->endpoints)
            {
                result.push_back({ ProgramIdentity{ state }, endpoint->contract });
            }
        }

        return result;
    }

    Result<void> InteropRouter::Publish(
        const std::shared_ptr<InteropProgramState>& owner,
        EndpointContract                            contract,
        std::vector<ProgramIdentity>                allowedCallers,
        EndpointPolicy                              policy,
        EndpointHandler                             handler,
        AsyncEndpointHandler                        asyncHandler
    )
    {
        if (!Alive(owner) || owner->router.lock().get() != this)
        {
            return Stale();
        }
        if (!ValidContract(contract) || (!handler && !asyncHandler))
        {
            return Invalid("Invalid endpoint contract or empty handler.");
        }

        for (const auto& identity : allowedCallers)
        {
            const auto caller = identity.m_pState.lock();
            if (!Alive(caller))
            {
                return Stale();
            }

            if (caller == owner || caller->router.lock().get() != this)
            {
                return Denied();
            }
        }

        for (const auto& endpoint : owner->endpoints)
        {
            if (SameKey(endpoint->contract, contract))
            {
                return Error{
                    ErrorCode::InteropDuplicateEndpoint,
                    "Endpoint name and version already published."
                };
            }
        }

        auto endpoint = std::make_shared<InteropEndpointState>(InteropEndpointState{
            std::move(contract),
            std::move(allowedCallers),
            policy,
            std::move(handler),
            std::move(asyncHandler)
        });

        owner->endpoints.push_back(std::move(endpoint));

        return {};
    }

    Result<ProgramLink> InteropRouter::Bind(
        const std::shared_ptr<InteropProgramState>& caller,
        const ProgramIdentity&                      targetIdentity,
        const EndpointContract&                     contract,
        EndpointPolicy                              policy
    )
    {
        const auto target = targetIdentity.m_pState.lock();
        if (!Alive(caller) || !Alive(target))
        {
            return Stale();
        }

        if (
            caller == target ||
            caller->router.lock().get() != this ||
            target->router.lock().get() != this
        )
        {
            return Denied();
        }

        if (!ValidContract(contract))
        {
            return Invalid("Invalid import contract.");
        }

        const auto found = std::find_if(
            target->endpoints.begin(),
            target->endpoints.end(),
            [&](const auto& endpoint)
            {
                return SameKey(endpoint->contract, contract);
            }
        );
        if (found == target->endpoints.end())
        {
            return Error{
                ErrorCode::InteropEndpointNotFound,
                "Endpoint name/version not published."
            };
        }

        const auto&           endpoint = *found;
        const ProgramIdentity callerIdentity{ caller };
        if (std::find(
            endpoint->allowedCallers.begin(),
            endpoint->allowedCallers.end(),
            callerIdentity
        ) == endpoint->allowedCallers.end())
        {
            return Denied();
        }

        if (
            contract.parameters != endpoint->contract.parameters ||
            contract.result != endpoint->contract.result
        )
        {
            return Error{
                ErrorCode::InteropContractMismatch,
                "Import and export scalar signatures differ."
            };
        }

        // Stale bindings may be discarded, but a live binding cannot be
        // replaced to reset its cumulative call budget.
        auto& bindings = caller->bindings;
        bindings.erase(
            std::remove_if(
                bindings.begin(),
                bindings.end(),
                [](const auto& binding)
                {
                    return !Alive(binding->target.lock()) || binding->endpoint.expired();
                }
            ),
            bindings.end()
        );

        for (const auto& binding : bindings)
        {
            if (binding->endpoint.lock() == endpoint)
            {
                return Error{
                    ErrorCode::InteropDuplicateBinding,
                    "Caller already bound this endpoint."
                };
            }
        }

        auto binding = std::make_shared<InteropBindingState>(
            InteropBindingState{
                caller,
                target,
                endpoint,
                policy
            }
        );

        bindings.push_back(binding);

        return ProgramLink{ binding };
    }

    Result<EndpointContract> InteropRouter::GetImportContract(
        const std::shared_ptr<InteropProgramState>& caller,
        const ProgramLink&                          link
    )
    {
        auto binding = link.m_pState.lock();
        if (!Alive(caller) || !binding || !Alive(binding->target.lock()))
        {
            return Stale();
        }

        if (binding->caller.lock() != caller)
        {
            return Denied();
        }

        auto endpoint = binding->endpoint.lock();
        if (!endpoint)
        {
            return Stale();
        }

        return endpoint->contract;
    }

    namespace
    {
        Result<std::unique_ptr<InteropCallState>> Admit(
            const std::shared_ptr<InteropBindingState>& binding,
            std::vector<HostValue>                      arguments,
            InteropDeadline                             deadline,
            bool                                        synchronous
        )
        {
            if (!binding)
            {
                return Stale();
            }

            const auto caller = binding->caller.lock();
            const auto target = binding->target.lock();
            const auto endpoint = binding->endpoint.lock();
            if (!Alive(caller) || !Alive(target) || !endpoint)
            {
                return Stale();
            }

            if (synchronous && !endpoint->handler)
            {
                return Error{
                    ErrorCode::StoreRequiresAsync,
                    "Endpoint requires asynchronous dispatch."
                };
            }
            if (caller->busy || target->busy)
            {
                return Error{
                    ErrorCode::InteropBusy,
                    "A participating Program already has an interop call."
                };
            }
            if (Expired(deadline))
            {
                return Error{
                    ErrorCode::InteropDeadlineExceeded,
                    "Interop deadline exceeded before admission."
                };
            }

            const auto& contract = endpoint->contract;
            if (arguments.size() != contract.parameters.size())
            {
                return Error{
                    ErrorCode::InteropContractMismatch,
                    "Interop argument count mismatch."
                };
            }

            std::size_t requestBytes = 0;
            for (std::size_t i = 0; i < arguments.size(); ++i)
            {
                if (!Matches(contract.parameters[i], arguments[i]))
                {
                    return Error{
                        ErrorCode::InteropContractMismatch,
                        "Interop argument type mismatch."
                    };
                }

                requestBytes += Width(contract.parameters[i]);
            }

            const auto responseBytes = Width(contract.result);
            if (
                requestBytes > binding->policy.maxRequestBytes ||
                requestBytes > endpoint->policy.maxRequestBytes ||
                responseBytes > binding->policy.maxResponseBytes ||
                responseBytes > endpoint->policy.maxResponseBytes
            )
            {
                return Error{
                    ErrorCode::InteropPolicyDenied,
                    "Interop payload exceeds caller or receiver policy."
                };
            }

            if (
                binding->usedCalls >= binding->policy.maxCalls ||
                endpoint->usedCalls >= endpoint->policy.maxCalls
            )
            {
                return Error{
                    ErrorCode::InteropQuotaExceeded,
                    "Interop call budget exhausted."
                };
            }

            auto call = std::make_unique<InteropCallState>();
            call->caller = caller;
            call->target = target;
            call->endpoint = endpoint;
            call->arguments = std::move(arguments);
            call->deadline = deadline;

            const auto reserve = [&](
                const ServiceScope& scope,
                const ResourceId&   resource,
                std::uint64_t       units
            ) -> Result<void>
            {
                auto lease = scope.ReserveResource(resource, units);
                if (!lease)
                {
                    return lease.GetError();
                }

                call->leases.push_back(std::move(lease).Value());

                return {};
            };

            const auto bytes = static_cast<std::uint64_t>(requestBytes + responseBytes);
            for (const auto& pair : { std::make_pair(caller, true), std::make_pair(target, false) })
            {
                auto calls = reserve(
                    pair.first->services,
                    pair.second ? InteropResources::OutboundCalls() : InteropResources::InboundCalls(),
                    1
                );
                if (!calls)
                {
                    return calls.GetError();
                }

                auto payload = reserve(
                    pair.first->services,
                    pair.second ? InteropResources::OutboundBytes() : InteropResources::InboundBytes(),
                    bytes
                );
                if (!payload)
                {
                    return payload.GetError();
                }
            }

            // No cumulative charge or busy mark before all four reservations
            // succeed. RAII rolls back any partial resource admission.
            ++binding->usedCalls;
            ++endpoint->usedCalls;

            caller->busy = true;
            target->busy = true;

            call->admitted = true;

            return call;
        }
    }
}

namespace nexus
{
    bool ProgramIdentity::operator==(const ProgramIdentity& other) const noexcept
    {
        return !m_pState.owner_before(other.m_pState) && !other.m_pState.owner_before(m_pState);
    }

    bool ProgramIdentity::IsAlive() const noexcept
    {
        return detail::Alive(m_pState.lock());
    }

    ResourceId InteropResources::OutboundCalls()
    {
        return ResourceId{ "nexus.interop.outbound.calls" };
    }

    ResourceId InteropResources::InboundCalls()
    {
        return ResourceId{ "nexus.interop.inbound.calls" };
    }

    ResourceId InteropResources::OutboundBytes()
    {
        return ResourceId{ "nexus.interop.outbound.bytes" };
    }

    ResourceId InteropResources::InboundBytes()
    {
        return ResourceId{ "nexus.interop.inbound.bytes" };
    }

    ProgramCall::ProgramCall(std::unique_ptr<detail::InteropCallState> state) noexcept:
        m_pState{ std::move(state) }
    {}
    ProgramCall::ProgramCall(ProgramCall&&) noexcept = default;
    ProgramCall& ProgramCall::operator=(ProgramCall&&) noexcept = default;
    ProgramCall::~ProgramCall() = default;

    Result<AsyncPollStatus> ProgramCall::Poll()
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "ProgramCall is moved-from."
            };
        }

        auto& call = *m_pState;
        if (call.polling)
        {
            return Error{
                ErrorCode::InteropBusy,
                "Reentrant ProgramCall::Poll is not supported."
            };
        }

        if (call.outcome || call.cancelled)
        {
            return AsyncPollStatus::Ready;
        }

        call.polling = true;

        struct Guard
        {
            bool& flag;

            ~Guard()
            {
                flag = false;
            }
        };

        Guard guard{ call.polling };

        try
        {
            if (!call.CheckLive())
            {
                return AsyncPollStatus::Ready;
            }
            if (!call.started)
            {
                call.started = true;
                if (call.endpoint->asyncHandler)
                {
                    auto operation = call.endpoint->asyncHandler(call.arguments);
                    if (operation)
                    {
                        call.operation.emplace(std::move(operation).Value());
                    }

                    if (!call.CheckLive())
                    {
                        return AsyncPollStatus::Ready;
                    }

                    if (!operation)
                    {
                        call.Complete(operation.GetError());
                        return AsyncPollStatus::Ready;
                    }
                }
                else
                {
                    call.CompleteValue(call.endpoint->handler(call.arguments));
                    return AsyncPollStatus::Ready;
                }
            }

            auto status = call.operation->Poll();
            if (!call.CheckLive())
            {
                return AsyncPollStatus::Ready;
            }
            if (!status)
            {
                call.Complete(status.GetError());
                return AsyncPollStatus::Ready;
            }
            if (status.Value() == AsyncPollStatus::Pending)
            {
                return AsyncPollStatus::Pending;
            }

            auto result = call.operation->TakeResult();
            if (!call.CheckLive())
            {
                return AsyncPollStatus::Ready;
            }

            if (!result)
            {
                call.Complete(result.GetError());
            }
            else if (result.Value().size() != 1)
            {
                call.Complete(Error{
                    ErrorCode::InteropContractMismatch,
                    "Interop requires exactly one result."
                });
            }
            else
            {
                call.CompleteValue(std::move(result.Value().front()));
            }
        }
        catch (const std::exception& exception)
        {
            call.Complete(Error{
                ErrorCode::InteropHandlerFailed,
                std::string("Interop handler threw an exception [") + exception.what() + "]"
            });
        }
        catch (...)
        {
            call.Complete(Error{
                ErrorCode::InteropHandlerFailed,
                "Interop handler threw an unknown exception."
            });
        }

        return AsyncPollStatus::Ready;
    }

    Result<HostValue> ProgramCall::TakeResult()
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "ProgramCall is moved-from."
            };
        }

        auto& call = *m_pState;
        if (call.polling || (!call.outcome && !call.cancelled))
        {
            return Error{
                ErrorCode::AsyncOperationNotReady,
                "Interop call is pending."
            };
        }

        if (call.taken)
        {
            return Error{
                ErrorCode::AsyncResultAlreadyTaken,
                "Interop result already taken."
            };
        }

        call.taken = true;

        if (call.cancelled)
        {
            return Error{
                ErrorCode::InteropCancelled,
                "Interop call cancelled."
            };
        }

        return std::move(*call.outcome);
    }

    void ProgramCall::Cancel() noexcept
    {
        if (!m_pState || m_pState->outcome || m_pState->cancelled)
        {
            return;
        }

        m_pState->cancelled = true;

        if (!m_pState->polling)
        {
            m_pState->Release();
        }
    }

    Result<HostValue> ProgramLink::Call(std::vector<HostValue> arguments) const
    {
        auto admitted = detail::Admit(m_pState.lock(), std::move(arguments), std::nullopt, true);
        if (!admitted)
        {
            return admitted.GetError();
        }

        ProgramCall call{ std::move(admitted).Value() };

        // A dual-mode endpoint must use its synchronous handler on this path.
        auto& state = *call.m_pState;
        state.polling = true;

        try
        {
            state.CompleteValue(state.endpoint->handler(state.arguments));
        }
        catch (...)
        {
            state.Complete(Error{
                ErrorCode::InteropHandlerFailed,
                "Interop handler threw an exception."
            });
        }

        state.polling = false;

        return call.TakeResult();
    }

    Result<ProgramCall> ProgramLink::CallAsync(std::vector<HostValue> arguments, InteropDeadline deadline) const
    {
        auto admitted = detail::Admit(m_pState.lock(), std::move(arguments), deadline, false);
        if (!admitted)
        {
            return admitted.GetError();
        }

        return ProgramCall{ std::move(admitted).Value() };
    }
}
