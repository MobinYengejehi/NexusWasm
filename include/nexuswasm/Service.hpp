#pragma once

#ifndef NEXUSWASM_SERVICE_HEADER
#define NEXUSWASM_SERVICE_HEADER

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nexuswasm/Export.hpp>
#include <nexuswasm/Result.hpp>

namespace nexus
{
    class ServiceId final
    {
    public:
        explicit ServiceId(std::string name):
            m_sName{ std::move(name) }
        {}

        [[nodiscard]]
        const std::string& Name() const noexcept
        {
            return m_sName;
        }

        [[nodiscard]]
        bool operator==(const ServiceId& other) const noexcept
        {
            return m_sName == other.m_sName;
        }

        [[nodiscard]]
        bool operator!=(const ServiceId& other) const noexcept
        {
            return !(*this == other);
        }

    private:
        std::string m_sName;
    };

    struct FrontendId final
    {
        std::string   name;
        std::uint32_t version = 0;

        [[nodiscard]]
        bool operator==(const FrontendId& other) const noexcept
        {
            return name == other.name && version == other.version;
        }
    };

    struct ServiceDefinition final
    {
        ServiceId                id;
        std::uint32_t            contractVersion;
        std::vector<std::string> operations;
    };

    enum class Capability: std::uint8_t
    {
        Denied,
        Granted
    };

    struct ServicePolicy final
    {
        std::vector<std::string> operations;

        std::size_t   maxRequestBytes = (std::numeric_limits<std::size_t>::max)();
        std::uint64_t maxCalls = (std::numeric_limits<std::uint64_t>::max)();
        std::size_t   maxResponseBytes = (std::numeric_limits<std::size_t>::max)();
    };

    // Result of attempting to install a Runtime default provider. Existing
    // providers are intentionally preserved and reported, not overwritten.
    enum class ProviderInstallStatus : std::uint8_t
    {
        Installed,
        PreservedExisting
    };

    // Namespaced resource identity. One ResourceId must use one consistent
    // unit across every scope and service that reserves it.
    class ResourceId final
    {
    public:
        explicit ResourceId(std::string name):
            m_sName{ std::move(name) }
        {}

        [[nodiscard]]
        const std::string& Name() const noexcept
        {
            return m_sName;
        }

        [[nodiscard]]
        bool operator==(const ResourceId& other) const noexcept
        {
            return m_sName == other.m_sName;
        }

    private:
        std::string m_sName;
    };

    enum class ServiceScopeKind: std::uint8_t
    {
        Runtime,
        Realm,
        Program,
        Instance
    };

    struct ServiceScopeId final
    {
        ServiceScopeKind kind;
        std::uint64_t    value;

        [[nodiscard]]
        bool operator==(const ServiceScopeId& other) const noexcept
        {
            return kind == other.kind && value == other.value;
        }
    };

    struct ResourceAccount final
    {
        ServiceScopeId scope;
        std::uint64_t  usedCalls;
        std::uint64_t  maxCalls;
    };

    struct ResourceUsageAccount final
    {
        ServiceScopeId scope;
        std::uint64_t  usedUnits;
        std::uint64_t  maxUnits;
        bool           hasLimit;
    };

    struct ResourceUsage final
    {
        ResourceId                        resource;
        std::vector<ResourceUsageAccount> accounts;
        std::uint64_t                     effectiveLimit;
        std::uint64_t                     availableUnits;
    };

    using ServicePayload = std::vector<std::uint8_t>;

    struct ServiceRequest final
    {
        ServiceId      service;
        std::uint32_t  contractVersion;
        FrontendId     frontend;
        std::string    operation;
        ServicePayload payload;
    };

    // A provider gets a service-scoped snapshot, never a Runtime or Store.
    struct RequestContext final
    {
        ServiceId      service;
        std::uint32_t  contractVersion;
        FrontendId     frontend;
        std::string    operation;
        ServiceScopeId origin;
        ServiceScopeId provider;
        ServicePolicy  effectivePolicy;

        // Root-to-origin accounting snapshots after reserving this call.
        std::vector<ResourceAccount> accounts;
    };

    using ServiceProvider = std::function<Result<ServicePayload>(const RequestContext&, const ServicePayload&)>;

    namespace detail
    {
        struct ServiceScopeState;
        struct ResourceReservationState;
    }

    // Move-only RAII lease. Destroying or Reset() releases its units from all
    // ancestor resource accounts exactly once.
    class NEXUSWASM_API ResourceReservation final
    {
    public:
        ResourceReservation() noexcept = default;

        ResourceReservation(const ResourceReservation&) = delete;
        ResourceReservation& operator=(const ResourceReservation&) = delete;

        ResourceReservation(ResourceReservation&&) noexcept = default;
        ResourceReservation& operator=(ResourceReservation&&) noexcept = default;

        ~ResourceReservation() = default;

        [[nodiscard]]
        bool IsActive() const noexcept
        {
            return static_cast<bool>(m_pState);
        }

        void Reset() noexcept
        {
            m_pState.reset();
        }

    private:
        std::shared_ptr<detail::ResourceReservationState> m_pState;

        explicit ResourceReservation(std::shared_ptr<detail::ResourceReservationState> state) noexcept:
            m_pState{ std::move(state) }
        {}

        friend class ServiceScope;
    };

    // Copyable host-side handle. Copies share authority and accounting.
    // This is not a guest capability token or a Wasmtime handle.
    class FileSystemService;

    class NEXUSWASM_API ServiceScope final
    {
    public:
        ServiceScope() noexcept = default;

        ServiceScope(const ServiceScope&) noexcept = default;
        ServiceScope& operator=(const ServiceScope&) noexcept = default;

        ServiceScope(ServiceScope&&) noexcept = default;
        ServiceScope& operator=(ServiceScope&&) noexcept = default;

        ~ServiceScope() = default;

        [[nodiscard]]
        static Result<ServiceScope> CreateRoot();

        [[nodiscard]]
        Result<ServiceScope> CreateChild() const;

        [[nodiscard]]
        Result<ServiceScopeId> Identity() const;

        [[nodiscard]]
        Result<void> RegisterService(ServiceDefinition definition) const;

        [[nodiscard]]
        Result<void> RegisterFrontend(
            const ServiceId& service,
            FrontendId       frontend
        ) const;

        [[nodiscard]]
        Result<void> SetCapability(
            const ServiceId& service,
            Capability       capability,
            ServicePolicy    policy
        ) const;

        [[nodiscard]]
        Result<void> DefineProvider(
            const ServiceId& service,
            std::uint32_t    contractVersion,
            ServiceProvider  provider
        ) const;

        // Runtime-only installation path for library-provided defaults.
        // Existing Runtime providers are preserved rather than replaced.
        [[nodiscard]]
        Result<ProviderInstallStatus> DefineDefaultProvider(
            const ServiceId& service,
            std::uint32_t    contractVersion,
            ServiceProvider  provider
        ) const;

        // A limit is configured once per resource per scope. The effective
        // limit is the minimum configured limit along the Runtime-to-scope path.
        [[nodiscard]]
        Result<void> SetResourceLimit(const ResourceId& resource, std::uint64_t maxUnits) const;

        // Reserves units atomically at this scope and every ancestor.
        [[nodiscard]]
        Result<ResourceReservation> ReserveResource(const ResourceId& resource, std::uint64_t units = 1) const;

        [[nodiscard]]
        Result<ResourceUsage> GetResourceUsage(const ResourceId& resource) const;

        [[nodiscard]]
        Result<ResourceAccount> GetResourceAccount(const ServiceId& service) const;

        [[nodiscard]]
        Result<ServicePayload> Dispatch(const ServiceRequest& request) const;

    private:
        friend class FileSystemService;

        std::shared_ptr<detail::ServiceScopeState> m_pState;

        explicit ServiceScope(std::shared_ptr<detail::ServiceScopeState> state) noexcept:
            m_pState{ std::move(state) }
        {}
    };

    // A custom contract supplies Request/Response types, Id(), Version(),
    // and explicit EncodeRequest/DecodeRequest/EncodeResponse/DecodeResponse
    // functions returning Result<T>. No type hash or unchecked native cast.
    template<typename Contract>
    using TypedServiceProvider = std::function<Result<typename Contract::Response>(
        const RequestContext&,
        const typename Contract::Request&
    )>;

    template<typename Contract>
    [[nodiscard]]
    Result<void> DefineTypedProvider(
        const ServiceScope&            scope,
        TypedServiceProvider<Contract> provider
    )
    {
        if (!provider)
        {
            return Error{
                ErrorCode::InvalidServiceDefinition,
                "Typed service provider cannot be empty."
            };
        }

        return scope.DefineProvider(
            Contract::Id(),
            Contract::Version(),
            [provider = std::move(provider)](
                const RequestContext& context,
                const ServicePayload& payload
            ) -> Result<ServicePayload>
            {
                auto request = Contract::DecodeRequest(payload);
                if (!request)
                {
                    return request.GetError();
                }

                auto response = provider(context, request.Value());
                if (!response)
                {
                    return response.GetError();
                }

                return Contract::EncodeResponse(response.Value());
            }
        );
    }

    template<typename Contract>
    [[nodiscard]]
    Result<typename Contract::Response> DispatchTyped(
        const ServiceScope&               scope,
        const FrontendId&                 frontend,
        std::string_view                  operation,
        const typename Contract::Request& request
    )
    {
        auto payload = Contract::EncodeRequest(request);
        if (!payload)
        {
            return payload.GetError();
        }

        auto response = scope.Dispatch(ServiceRequest{
            Contract::Id(),
            Contract::Version(),
            frontend,
            std::string{ operation },
            std::move(payload).Value()
        });
        if (!response)
        {
            return response.GetError();
        }

        return Contract::DecodeResponse(response.Value());
    }
}

#endif
