#include <nexuswasm/Service.hpp>

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <set>

#include "filesystem/FileSystemPath.hpp"

namespace nexus::detail
{
    struct ServiceRegistration final
    {
        ServiceDefinition       definition;
        std::vector<FrontendId> frontends;
    };

    struct ServiceRegistryState final
    {
        // Shared by all descendants of one Runtime. Never held during
        // a provider call (including reentrant dispatch).
        std::mutex mutex;

        std::unordered_map<std::string, ServiceRegistration> services;
    };

    struct ServiceAuthority final
    {
        Capability    capability;
        ServicePolicy policy;
    };

    struct ScopedServiceState final
    {
        std::optional<ServiceAuthority>        authority;
        std::shared_ptr<const ServiceProvider> provider;

        std::uint64_t usedCalls = 0;
    };

    struct ScopedResourceState final
    {
        std::optional<std::uint64_t> limit;
        std::uint64_t                usedUnits = 0;
    };

    struct ServiceScopeState final
    {
        std::shared_ptr<ServiceRegistryState> registry;
        std::shared_ptr<ServiceScopeState>    parent;

        ServiceScopeId identity;

        std::unordered_map<std::string, ScopedServiceState>  services;
        std::unordered_map<std::string, ScopedResourceState> resources;

        // Immutable, separately typed mount configuration. Not the per-command
        // byte-dispatch provider and not a process-global scope table.
        std::shared_ptr<const std::vector<FileSystemMount>> filesystem;
        bool                                                filesystemDisabled = false;

        ServiceScopeState(
            std::shared_ptr<ServiceRegistryState> registryState,
            std::shared_ptr<ServiceScopeState>    parentState,
            const ServiceScopeId                  scopeId
        ):
            registry{ std::move(registryState) },
            parent{ std::move(parentState) },
            identity{ scopeId }
        {}
    };

    struct ResourceReservationState final
    {
        std::shared_ptr<ServiceRegistryState>           registry;
        std::vector<std::shared_ptr<ServiceScopeState>> accounts;

        std::string   resource;
        std::uint64_t units = 0;
        bool          armed = false;

        ~ResourceReservationState() noexcept
        {
            if (!armed || !registry || units == 0)
            {
                return;
            }

            try
            {
                const std::lock_guard<std::mutex> lock{ registry->mutex };

                for (const auto& account : accounts)
                {
                    const auto entry = account->resources.find(resource);
                    if (entry != account->resources.end())
                    {
                        if (entry->second.usedUnits >= units)
                        {
                            entry->second.usedUnits -= units;
                        }
                        else
                        {
                            // Preserve the invariant rather than underflow if
                            // internal state is ever corrupted.
                            entry->second.usedUnits = 0;
                        }
                    }
                }
            }
            catch (...)
            {
                // Destructors and explicit Reset() must never throw.
            }
        }
    };

    namespace
    {
        // Scope identities are process-local diagnostics, not service IDs,
        // guest handles or cross-process credentials.
        std::atomic<std::uint64_t> nextScopeId{ 1 };

        Result<ServiceScopeId> MakeScopeId(const ServiceScopeKind kind)
        {
            auto value = nextScopeId.load(std::memory_order_relaxed);
            while (value != (std::numeric_limits<std::uint64_t>::max)())
            {
                if (nextScopeId.compare_exchange_weak(
                    value,
                    value + 1,
                    std::memory_order_relaxed
                ))
                {
                    return ServiceScopeId{ kind, value };
                }
            }

            return Error{
                ErrorCode::InvalidState,
                "Service scope identity space is exhausted."
            };
        }

        bool ValidName(const std::string_view name) noexcept
        {
            if (name.empty() || name.size() > 128)
            {
                return false;
            }

            for (const char c : name)
            {
                if (!(
                    (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') ||
                    c == '.' || c == '_' || c == '-'
                ))
                {
                    return false;
                }
            }

            return true;
        }

        bool ContainsOperation(
            const std::vector<std::string>& operations,
            const std::string_view          operation
        )
        {
            return std::find(operations.begin(), operations.end(), operation) != operations.end();
        }

        bool ValidOperations(const std::vector<std::string>& operations)
        {
            for (auto current = operations.begin(); current != operations.end(); ++current)
            {
                if (!ValidName(*current) || std::find(operations.begin(), current, *current) != current)
                {
                    return false;
                }
            }

            return true;
        }

        Error InvalidScope()
        {
            return Error{
                ErrorCode::InvalidState,
                "ServiceScope is empty or in a moved-from state."
            };
        }

        Error UnknownService(const ServiceId& service)
        {
            return Error{
                ErrorCode::ServiceNotFound,
                "Service is not registered: '" + service.Name() + "'."
            };
        }

        Error Denied(
            const ErrorCode      code,
            const ServiceId&     service,
            const ServiceScopeId scope,
            const char*          reason
        )
        {
            return Error{
                code,
                "Service '" + service.Name() + "' denied at scope " +
                std::to_string(scope.value) + ": " + reason
            };
        }

        std::uint64_t CallLimit(const ScopedServiceState& state) noexcept
        {
            if (state.authority)
            {
                if (state.authority->capability == Capability::Denied)
                {
                    return 0;
                }

                return state.authority->policy.maxCalls;
            }

            return (std::numeric_limits<std::uint64_t>::max)();
        }

        struct PreparedRequest final
        {
            std::shared_ptr<const ServiceProvider> provider;
            RequestContext                         context;
        };

        Result<PreparedRequest> PrepareRequest(
            const std::shared_ptr<ServiceScopeState>& scope,
            const ServiceRequest&                     request
        )
        {
            const std::lock_guard<std::mutex> lock{ scope->registry->mutex };

            const auto registration = scope->registry->services.find(request.service.Name());
            if (registration == scope->registry->services.end())
            {
                return UnknownService(request.service);
            }

            const auto& registered = registration->second;
            if (registered.definition.contractVersion != request.contractVersion)
            {
                return Error{
                    ErrorCode::ServiceContractMismatch,
                    "Service contract version mismatch: '" + request.service.Name() + "'."
                };
            }

            if (std::find(registered.frontends.begin(), registered.frontends.end(), request.frontend) == registered.frontends.end())
            {
                return Error{
                    ErrorCode::ServiceFrontendNotFound,
                    "Frontend is not registered for service '" + request.service.Name() + "'."
                };
            }

            if (!ContainsOperation(registered.definition.operations, request.operation))
            {
                return Error{
                    ErrorCode::InvalidServiceRequest,
                    "Unknown service operation: '" + request.operation + "'."
                };
            }

            std::vector<ServiceScopeState*> chain;
            for (auto current = scope.get(); current != nullptr; current = current->parent.get())
            {
                chain.push_back(current);
            }

            std::reverse(chain.begin(), chain.end());

            ServicePolicy effective;
            effective.operations = registered.definition.operations;

            // Authority is evaluated root-first. Root must grant explicitly;
            // missing child entries inherit, explicit child entries intersect.
            for (auto* current : chain)
            {
                const auto entry = current->services.find(request.service.Name());
                const bool hasAuthority = entry != current->services.end() && entry->second.authority.has_value();

                if (!hasAuthority)
                {
                    if (current->parent == nullptr)
                    {
                        return Denied(ErrorCode::ServiceCapabilityDenied, request.service, current->identity, "no root grant.");
                    }

                    continue;
                }

                const auto& authority = *entry->second.authority;
                if (authority.capability != Capability::Granted)
                {
                    return Denied(ErrorCode::ServiceCapabilityDenied, request.service, current->identity, "explicit denial.");
                }

                if (!ContainsOperation(authority.policy.operations, request.operation))
                {
                    return Denied(ErrorCode::ServicePolicyDenied, request.service, current->identity, "operation is not allowed.");
                }

                if (request.payload.size() > authority.policy.maxRequestBytes)
                {
                    return Denied(ErrorCode::ServicePolicyDenied, request.service, current->identity, "request byte limit exceeded.");
                }

                effective.operations.erase(
                    std::remove_if(
                        effective.operations.begin(),
                        effective.operations.end(),
                        [&](const std::string& operation)
                        {
                            return !ContainsOperation(authority.policy.operations, operation);
                        }
                    ),
                    effective.operations.end()
                );

                effective.maxRequestBytes = (std::min)(effective.maxRequestBytes, authority.policy.maxRequestBytes);
                effective.maxCalls = (std::min)(effective.maxCalls, authority.policy.maxCalls);
                effective.maxResponseBytes = (std::min)(effective.maxResponseBytes, authority.policy.maxResponseBytes);
            }

            // Check every account before changing any of them.
            std::vector<ScopedServiceState*> accounts;
            accounts.reserve(chain.size());

            for (auto* current : chain)
            {
                auto& account = current->services.try_emplace(request.service.Name()).first->second;
                if (account.usedCalls >= CallLimit(account))
                {
                    return Denied(ErrorCode::ServiceQuotaExceeded, request.service, current->identity, "call budget exhausted.");
                }

                accounts.push_back(&account);
            }

            // Resolve the nearest provider only after all authorization checks.
            std::shared_ptr<const ServiceProvider> provider;
            ServiceScopeId                         providerScope = scope->identity;

            for (std::size_t i = accounts.size(); i > 0; --i)
            {
                if (accounts[i - 1]->provider)
                {
                    provider = accounts[i - 1]->provider;
                    providerScope = chain[i - 1]->identity;
                    break;
                }
            }

            if (!provider)
            {
                return Error{
                    ErrorCode::ServiceProviderNotFound,
                    "No provider is available for service '" + request.service.Name() + "'."
                };
            }

            RequestContext context{
                request.service,
                request.contractVersion,
                request.frontend,
                request.operation,
                scope->identity,
                providerScope,
                std::move(effective),
                {}
            };

            context.accounts.reserve(accounts.size());
            for (std::size_t i = 0; i < accounts.size(); ++i)
            {
                context.accounts.push_back(ResourceAccount{
                    chain[i]->identity,
                    accounts[i]->usedCalls + 1,
                    CallLimit(*accounts[i])
                });
            }

            // All potentially allocating preparation is complete. A dispatched
            // attempt is charged once, even if the provider fails or throws.
            for (auto* account : accounts)
            {
                ++account->usedCalls;
            }

            return PreparedRequest{ std::move(provider), std::move(context) };
        }
    }
}

namespace nexus
{
    Result<void> FileSystemService::Register(const ServiceScope& runtime)
    {
        if (!runtime.m_pState)
        {
            return detail::InvalidScope();
        }

        const auto state = runtime.m_pState;
        if (state->parent || state->identity.kind != ServiceScopeKind::Runtime)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Filesystem registration is Runtime-only."
            };
        }

        const auto id = Id();
        const auto operations = Operations();
        const auto frontend = WasiPreview1Frontend();

        std::lock_guard<std::mutex> lock{ state->registry->mutex };

        auto&      services = state->registry->services;
        const auto found = services.find(id.Name());
        if (found == services.end())
        {
            services.emplace(
                id.Name(),
                detail::ServiceRegistration{
                    { id, Version(), operations },
                    { frontend }
                }
            );
            return {};
        }

        // DefineDefaultProviders may already have registered this contract.
        if (
            found->second.definition.contractVersion != Version() ||
            found->second.definition.operations != operations
        )
        {
            return Error{
                ErrorCode::ServiceContractMismatch,
                "Filesystem service registration conflicts."
            };
        }

        auto& frontends = found->second.frontends;
        if (std::find(frontends.begin(), frontends.end(), frontend) == frontends.end())
        {
            frontends.push_back(frontend);
        }

        return {};
    }

    Result<void> FileSystemService::Define(const ServiceScope& scope, std::vector<FileSystemMount> mounts)
    {
        if (!scope.m_pState)
        {
            return detail::InvalidScope();
        }

        if (mounts.empty() || mounts.size() > 64)
        {
            return Error{
                ErrorCode::FileSystemInvalidConfiguration,
                "Invalid filesystem mount count."
            };
        }

        std::set<std::string> paths;
        for (const auto& mount : mounts)
        {
            if (
                !mount.provider ||
                !detail::ValidMountPath(mount.guestPath) ||
                !paths.insert(mount.guestPath).second
            )
            {
                return Error{
                    ErrorCode::FileSystemInvalidConfiguration,
                    "Invalid filesystem mount."
                };
            }
        }

        auto owned = std::make_shared<const std::vector<FileSystemMount>>(std::move(mounts));

        const auto state = scope.m_pState;

        const std::lock_guard<std::mutex> lock{ state->registry->mutex };
        if (state->filesystem || state->filesystemDisabled)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Filesystem already configured at scope."
            };
        }

        state->filesystem = std::move(owned);

        return {};
    }

    Result<void> FileSystemService::Disable(const ServiceScope& scope)
    {
        if (!scope.m_pState)
        {
            return detail::InvalidScope();
        }

        const auto state = scope.m_pState;

        const std::lock_guard<std::mutex> lock{ state->registry->mutex };

        if (state->filesystem || state->filesystemDisabled)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Filesystem already configured at scope."
            };
        }

        state->filesystemDisabled = true;

        return {};
    }

    Result<FileSystemScopeBinding> FileSystemService::Resolve(const ServiceScope& scope)
    {
        if (!scope.m_pState)
        {
            return detail::InvalidScope();
        }

        const auto state = scope.m_pState;
        const auto id = Id().Name();

        FileSystemScopeBinding binding;

        std::shared_ptr<const std::vector<FileSystemMount>> mounts;
        {
            const std::lock_guard<std::mutex> lock{ state->registry->mutex };

            binding.discoveryAllowed = true;

            bool rootGranted = false;
            for (auto current = state; current; current = current->parent)
            {
                if (current->filesystemDisabled)
                {
                    binding.disabled = true;
                    binding.discoveryAllowed = false;
                    binding.owner = current->identity;
                    return binding;
                }

                if (!mounts && current->filesystem)
                {
                    mounts = current->filesystem;
                    binding.owner = current->identity;
                }

                const auto entry = current->services.find(id);
                if (entry != current->services.end() && entry->second.authority)
                {
                    const auto& authority = *entry->second.authority;
                    const bool  granted = (
                        authority.capability == Capability::Granted &&
                        detail::ContainsOperation(authority.policy.operations, "prestat")
                    );

                    if (!granted)
                    {
                        binding.discoveryAllowed = false;
                    }
                    if (!current->parent)
                    {
                        rootGranted = granted;
                    }
                }
            }

            binding.discoveryAllowed = binding.discoveryAllowed && rootGranted;
        }

        // Copy outside the service registry lock; backend lifetime is pinned.
        if (mounts)
        {
            binding.mounts = *mounts;
        }

        return binding;
    }

    Result<ProviderInstallStatus> FileSystemService::DefineDefault(
        const ServiceScope&    runtime,
        MemoryFileSystemLimits limits
    )
    {
        if (!runtime.m_pState)
        {
            return detail::InvalidScope();
        }

        const auto state = runtime.m_pState;
        if (state->parent || state->identity.kind != ServiceScopeKind::Runtime)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Default filesystem is Runtime-only."
            };
        }

        const auto id = Id();

        // Validate an existing registration without mutating state. Allocate
        // the memory backend outside the registry lock; recheck on publish.
        const auto operations = Operations();
        const auto frontend = WasiPreview1Frontend();

        auto checkRegistration = [&]() -> Result<void>
        {
            const auto found = state->registry->services.find(id.Name());
            if (
                found != state->registry->services.end() &&
                (
                    found->second.definition.contractVersion != Version() ||
                    found->second.definition.operations != operations
                )
            )
            {
                return Error{
                    ErrorCode::ServiceContractMismatch,
                    "Filesystem service registration conflicts."
                };
            }

            return {};
        };
        auto registerIfAbsent = [&]()
        {
            auto inserted = state->registry->services.try_emplace(
                id.Name(),
                detail::ServiceRegistration{
                    { id, Version(), operations },
                    { frontend }
                }
            );

            auto& frontends = inserted.first->second.frontends;
            if (std::find(frontends.begin(), frontends.end(), frontend) == frontends.end())
            {
                frontends.push_back(frontend);
            }
        };

        {
            const std::lock_guard<std::mutex> lock{ state->registry->mutex };

            auto checked = checkRegistration();
            if (!checked)
            {
                return checked.GetError();
            }

            if (state->filesystem || state->filesystemDisabled)
            {
                registerIfAbsent();
                return ProviderInstallStatus::PreservedExisting;
            }
        }

        auto memory = CreateMemoryFileSystem(limits);
        if (!memory)
        {
            return memory.GetError();
        }

        auto mounts = std::make_shared<const std::vector<FileSystemMount>>(
            std::vector<FileSystemMount>{
                {
                    "/",
                    std::move(memory).Value(),
                    { true, true, true, true, true, true }
                }
            }
        );

        const std::lock_guard<std::mutex> lock{ state->registry->mutex };

        auto checked = checkRegistration();
        if (!checked)
        {
            return checked.GetError();
        }

        registerIfAbsent();
        if (state->filesystem || state->filesystemDisabled)
        {
            return ProviderInstallStatus::PreservedExisting;
        }

        state->filesystem = std::move(mounts);

        return ProviderInstallStatus::Installed;
    }

    Result<ServiceScope> ServiceScope::CreateRoot()
    {
        auto identity = detail::MakeScopeId(ServiceScopeKind::Runtime);
        if (!identity)
        {
            return identity.GetError();
        }

        auto registry = std::make_shared<detail::ServiceRegistryState>();
        auto state = std::make_shared<detail::ServiceScopeState>(std::move(registry), nullptr, identity.Value());

        return ServiceScope{ std::move(state) };
    }

    Result<ServiceScope> ServiceScope::CreateChild() const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        ServiceScopeKind kind;
        switch (m_pState->identity.kind)
        {
        case ServiceScopeKind::Runtime:
            kind = ServiceScopeKind::Realm;
            break;
        case ServiceScopeKind::Realm:
            kind = ServiceScopeKind::Program;
            break;
        case ServiceScopeKind::Program:
            kind = ServiceScopeKind::Instance;
            break;
        default:
            return Error{
                ErrorCode::InvalidState,
                "An Instance service scope cannot create another scope."
            };
        }

        auto identity = detail::MakeScopeId(kind);
        if (!identity)
        {
            return identity.GetError();
        }

        auto state = std::make_shared<detail::ServiceScopeState>(m_pState->registry, m_pState, identity.Value());

        return ServiceScope{ std::move(state) };
    }

    Result<ServiceScopeId> ServiceScope::Identity() const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        return m_pState->identity;
    }

    Result<void> ServiceScope::RegisterService(ServiceDefinition definition) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if (m_pState->parent != nullptr)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Only a Runtime scope can register semantic services."
            };
        }

        if (
            !detail::ValidName(definition.id.Name()) ||
            definition.contractVersion == 0 ||
            definition.operations.empty() ||
            !detail::ValidOperations(definition.operations)
        )
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "A service requires a valid identity, nonzero contract version and unique operations."
            };
        }

        const auto key = definition.id.Name();

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        if (!m_pState->registry->services.try_emplace(key, detail::ServiceRegistration{ std::move(definition), {} }).second)
        {
            return Error{
                ErrorCode::DuplicateService,
                "Service already registered: '" + key + "'."
            };
        }

        return {};
    }

    Result<void> ServiceScope::RegisterFrontend(
        const ServiceId& service,
        FrontendId       frontend
    ) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if (m_pState->parent != nullptr)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Only a Runtime scope can register service frontends."
            };
        }

        if (!detail::ValidName(frontend.name) || frontend.version == 0)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Frontend requires a valid name and nonzero ABI version."
            };
        }

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        const auto it = m_pState->registry->services.find(service.Name());
        if (it == m_pState->registry->services.end())
        {
            return detail::UnknownService(service);
        }

        auto& frontends = it->second.frontends;
        if (std::find(frontends.begin(), frontends.end(), frontend) != frontends.end())
        {
            return Error{
                ErrorCode::DuplicateServiceFrontend,
                "Frontend is already registered for service '" + service.Name() + "'."
            };
        }

        frontends.push_back(std::move(frontend));

        return {};
    }

    Result<void> ServiceScope::SetCapability(
        const ServiceId& service,
        const Capability capability,
        ServicePolicy    policy
    ) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if ((capability != Capability::Granted && capability != Capability::Denied) || !detail::ValidOperations(policy.operations))
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Invalid capability or service policy."
            };
        }

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        const auto registration = m_pState->registry->services.find(service.Name());
        if (registration == m_pState->registry->services.end())
        {
            return detail::UnknownService(service);
        }

        for (const auto& operation : policy.operations)
        {
            if (!detail::ContainsOperation(registration->second.definition.operations, operation))
            {
                return Error{
                    ErrorCode::InvalidServiceDefinition,
                    "Policy contains an unregistered operation: '" + operation + "'."
                };
            }
        }

        auto& entry = m_pState->services.try_emplace(service.Name()).first->second;
        if (entry.authority)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Capability is already configured for this scope; live replacement and revocation are deferred."
            };
        }

        entry.authority.emplace(detail::ServiceAuthority{ capability, std::move(policy) });

        return {};
    }

    Result<void> ServiceScope::DefineProvider(
        const ServiceId&    service,
        const std::uint32_t contractVersion,
        ServiceProvider     provider
    ) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Service provider cannot be empty."
            };
        }

        // Construct before locking; even on error the callback is destroyed
        // after the lock is released.
        auto ownedProvider = std::make_shared<const ServiceProvider>(std::move(provider));

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        const auto registration = m_pState->registry->services.find(service.Name());
        if (registration == m_pState->registry->services.end())
        {
            return detail::UnknownService(service);
        }

        if (registration->second.definition.contractVersion != contractVersion)
        {
            return Error{
                ErrorCode::ServiceContractMismatch,
                "Provider contract version does not match registered service '" + service.Name() + "'."
            };
        }

        auto& entry = m_pState->services.try_emplace(service.Name()).first->second;
        if (entry.provider)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "A provider is already defined for this service in the current scope."
            };
        }

        entry.provider = std::move(ownedProvider);

        return {};
    }

    Result<ProviderInstallStatus> ServiceScope::DefineDefaultProvider(
        const ServiceId&    service,
        const std::uint32_t contractVersion,
        ServiceProvider     provider
    ) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if (m_pState->identity.kind != ServiceScopeKind::Runtime || m_pState->parent != nullptr)
        {
            return Error{
                ErrorCode::ServiceConfigurationConflict,
                "Default providers can only be installed at the Runtime scope."
            };
        }

        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Default service provider cannot be empty."
            };
        }

        auto ownedProvider = std::make_shared<const ServiceProvider>(std::move(provider));

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        const auto registration = m_pState->registry->services.find(service.Name());
        if (registration == m_pState->registry->services.end())
        {
            return detail::UnknownService(service);
        }

        if (registration->second.definition.contractVersion != contractVersion)
        {
            return Error{
                ErrorCode::ServiceContractMismatch,
                "Default provider contract version does not match registered service '" + service.Name() + "'."
            };
        }

        auto& entry = m_pState->services.try_emplace(service.Name()).first->second;
        if (entry.provider)
        {
            return ProviderInstallStatus::PreservedExisting;
        }

        entry.provider = std::move(ownedProvider);

        return ProviderInstallStatus::Installed;
    }

    Result<void> ServiceScope::SetResourceLimit(const ResourceId& resource, const std::uint64_t maxUnits) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if (!detail::ValidName(resource.Name()))
        {
            return Error{
                ErrorCode::InvalidResourceRequest,
                "Resource identity must be a valid 1-128 character ASCII name."
            };
        }

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        auto& entry = m_pState->resources.try_emplace(resource.Name()).first->second;
        if (entry.limit)
        {
            return Error{
                ErrorCode::ResourceLimitConfigurationConflict,
                "A resource limit is already configured for '" + resource.Name() + "' in this scope."
            };
        }

        if (entry.usedUnits > maxUnits)
        {
            return Error{
                ErrorCode::ResourceLimitExceeded,
                "The configured resource limit is below the resource units already in use."
            };
        }

        entry.limit = maxUnits;

        return {};
    }

    Result<ResourceReservation> ServiceScope::ReserveResource(
        const ResourceId&   resource,
        const std::uint64_t units
    ) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if (!detail::ValidName(resource.Name()) || units == 0)
        {
            return Error{
                ErrorCode::InvalidResourceRequest,
                "Resource identity must be valid and reservation units must be nonzero."
            };
        }

        std::vector<std::shared_ptr<detail::ServiceScopeState>> chain;
        for (auto current = m_pState; current != nullptr; current = current->parent)
        {
            chain.push_back(current);
        }

        std::reverse(chain.begin(), chain.end());

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        std::vector<detail::ScopedResourceState*> accounts;
        accounts.reserve(chain.size());

        const auto unlimited = (std::numeric_limits<std::uint64_t>::max)();

        for (const auto& current : chain)
        {
            auto&      account = current->resources.try_emplace(resource.Name()).first->second;
            const auto limit = account.limit.value_or(unlimited);

            if (account.usedUnits > limit || units > limit - account.usedUnits)
            {
                return Error{
                    ErrorCode::ResourceLimitExceeded,
                    "Resource '" + resource.Name() + "' limit exceeded at scope " +
                    std::to_string(current->identity.value) + "."
                };
            }

            accounts.push_back(&account);
        }

        // Allocate the lease before changing any counters. If allocation fails,
        // no resource usage has been reserved.
        auto lease = std::make_shared<detail::ResourceReservationState>();
        lease->registry = m_pState->registry;
        lease->accounts = chain;
        lease->resource = resource.Name();
        lease->units = units;

        for (auto* account : accounts)
        {
            account->usedUnits += units;
        }

        lease->armed = true;

        return ResourceReservation{ std::move(lease) };
    }

    Result<ResourceUsage> ServiceScope::GetResourceUsage(const ResourceId& resource) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        if (!detail::ValidName(resource.Name()))
        {
            return Error{
                ErrorCode::InvalidResourceRequest,
                "Resource identity must be a valid 1-128 character ASCII name."
            };
        }

        std::vector<std::shared_ptr<detail::ServiceScopeState>> chain;
        for (auto current = m_pState; current != nullptr; current = current->parent)
        {
            chain.push_back(current);
        }

        std::reverse(chain.begin(), chain.end());

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };

        const auto unlimited = (std::numeric_limits<std::uint64_t>::max)();

        ResourceUsage usage{ resource, {}, unlimited, unlimited };
        usage.accounts.reserve(chain.size());

        for (const auto& current : chain)
        {
            const auto entry = current->resources.find(resource.Name());
            const bool hasLimit = entry != current->resources.end() && entry->second.limit.has_value();
            const auto used = entry == current->resources.end() ? 0 : entry->second.usedUnits;
            const auto limit = hasLimit ? *entry->second.limit : unlimited;

            usage.accounts.push_back(ResourceUsageAccount{
                current->identity,
                used,
                limit,
                hasLimit
            });
            usage.effectiveLimit = (std::min)(usage.effectiveLimit, limit);

            const auto available = used >= limit ? 0 : limit - used;
            usage.availableUnits = (std::min)(usage.availableUnits, available);
        }

        return usage;
    }

    Result<ResourceAccount> ServiceScope::GetResourceAccount(const ServiceId& service) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        const std::lock_guard<std::mutex> lock{ m_pState->registry->mutex };
        if (m_pState->registry->services.find(service.Name()) == m_pState->registry->services.end())
        {
            return detail::UnknownService(service);
        }

        const auto it = m_pState->services.find(service.Name());
        if (it == m_pState->services.end())
        {
            return ResourceAccount{
                m_pState->identity,
                0,
                m_pState->parent ? (std::numeric_limits<std::uint64_t>::max)() : 0
            };
        }

        const std::uint64_t limit = (!m_pState->parent && !it->second.authority) ? 0 : detail::CallLimit(it->second);

        return ResourceAccount{ m_pState->identity, it->second.usedCalls, limit };
    }

    Result<ServicePayload> ServiceScope::Dispatch(const ServiceRequest& request) const
    {
        if (!m_pState)
        {
            return detail::InvalidScope();
        }

        // Keep this scope and ancestors alive even if the host releases its
        // original handle while the provider runs. No Store access occurs.
        auto scope = m_pState;
        auto prepared = detail::PrepareRequest(scope, request);
        if (!prepared)
        {
            return prepared.GetError();
        }

        try
        {
            const auto& current = prepared.Value();
            auto        response = (*current.provider)(current.context, request.payload);

            if (!response)
            {
                return response.GetError();
            }

            if (response.Value().size() > current.context.effectivePolicy.maxResponseBytes)
            {
                return Error{
                    ErrorCode::ServicePolicyDenied,
                    "Service provider response byte limit exceeded for '" + request.service.Name() + "'."
                };
            }

            return std::move(response).Value();
        }
        catch (const std::exception& exception)
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Service provider threw an exception: " + std::string{ exception.what() }
            };
        }
        catch (...)
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "Service provider threw an unknown exception."
            };
        }
    }
}
