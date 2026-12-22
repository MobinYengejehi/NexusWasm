#pragma once

#include <nexuswasm/ProgramInterop.hpp>

namespace nexus::detail
{
    struct InteropEndpointState;

    // Same serialized host ownership as the Realm's participating Stores.
    // No router lock may be held while guest/host callbacks execute.
    struct InteropProgramState final
    {
        ServiceScope                 services;
        std::weak_ptr<InteropRouter> router;

        bool alive = true;
        bool busy = false;

        std::vector<std::shared_ptr<InteropEndpointState>> endpoints;
        std::vector<std::shared_ptr<InteropBindingState>>  bindings;
    };

    class InteropRouter final : public std::enable_shared_from_this<InteropRouter>
    {
    public:
        std::shared_ptr<InteropProgramState> CreateProgram(ServiceScope services);

        static void Close(const std::shared_ptr<InteropProgramState>& program) noexcept;

        Result<std::vector<ProgramIdentity>> DiscoverPrograms();
        Result<std::vector<EndpointInfo>>    DiscoverEndpoints();

        Result<void> Publish(
            const std::shared_ptr<InteropProgramState>& owner,
            EndpointContract                            contract,
            std::vector<ProgramIdentity>                allowedCallers,
            EndpointPolicy                              policy,
            EndpointHandler                             handler,
            AsyncEndpointHandler                        asyncHandler
        );

        Result<ProgramLink> Bind(
            const std::shared_ptr<InteropProgramState>& caller,
            const ProgramIdentity&                      target,
            const EndpointContract&                     contract,
            EndpointPolicy                              policy
        );

        // Verify that the link issued to this Program is still live.
        static Result<EndpointContract> GetImportContract(
            const std::shared_ptr<InteropProgramState>& caller,
            const ProgramLink&                          link
        );

    private:
        std::vector<std::weak_ptr<InteropProgramState>> m_vPrograms;

        void Prune();
    };
}
