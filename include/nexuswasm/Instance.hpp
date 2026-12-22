#pragma once

#ifndef NEXUSWASM_INSTANCE_HEADER
#define NEXUSWASM_INSTANCE_HEADER

#include <array>
#include <cstddef>
#include <memory>
#include <string_view>
#include <type_traits>
#include <utility>

#include <nexuswasm/AsyncCall.hpp>
#include <nexuswasm/Export.hpp>
#include <nexuswasm/Result.hpp>
#include <nexuswasm/Service.hpp>
#include <nexuswasm/detail/Scalar.hpp>

namespace nexus
{
    namespace detail
    {
        struct InstanceState;
        struct AsyncCallState;
        class  ModuleGraph;
    }

    class ExecutionDomain;
    class Program;
    class AsyncInstantiation;

    class NEXUSWASM_API Instance final
    {
    public:
        Instance(const Instance&) = delete;
        Instance& operator=(const Instance&) = delete;

        Instance(Instance&&) noexcept;
        Instance& operator=(Instance&&) noexcept;

        ~Instance();

        [[nodiscard]]
        Result<ServiceScope> Services() const;

        template<typename ResultType, typename... Args>
        [[nodiscard]]
        Result<ResultType> Call(
            const std::string_view name,
            Args...                args
        )
        {
            static_assert(
                detail::IsSupportedScalar<ResultType>,
                "NexusWasm currently supports only i32, i64, f32 and f64 results"
            );

            static_assert(
                (detail::IsSupportedScalar<std::decay_t<Args>> && ...),
                "NexusWasm currently supports only i32, i64, f32 and f64 parameters"
            );

            const std::array<detail::ScalarValue, sizeof...(Args)> packedArgs{ detail::PackScalar(args)... };

            auto result = CallScalar(
                name,
                packedArgs.data(),
                packedArgs.size(),
                detail::ScalarKindOf<ResultType>()
            );

            if (!result)
            {
                return result.GetError();
            }

            return detail::UnpackScalar<ResultType>(result.Value());
        }

        template<typename ResultType, typename... Args>
        [[nodiscard]]
        Result<AsyncCall<ResultType>> CallAsync(
            const std::string_view name,
            Args...                args
        )
        {
            static_assert(
                detail::IsSupportedScalar<ResultType>,
                "NexusWasm currently supports only "
                "i32, i64, f32 and f64 async results"
            );

            static_assert(
                (detail::IsSupportedScalar<std::decay_t<Args>> && ...),
                "NexusWasm currently supports only "
                "i32, i64, f32 and f64 async parameters"
            );

            const std::array<detail::ScalarValue, sizeof...(Args)> packedArgs{ detail::PackScalar(args)... };

            auto stateResult = CallScalarAsync(name, packedArgs.data(), packedArgs.size(), detail::ScalarKindOf<ResultType>());
            if (!stateResult)
            {
                return stateResult.GetError();
            }

            return AsyncCall<ResultType>{ std::move(stateResult).Value() };
        }

    private:
        std::unique_ptr<detail::InstanceState> m_pState;

        explicit Instance(std::unique_ptr<detail::InstanceState> state) noexcept;

        [[nodiscard]]
        Result<detail::ScalarValue> CallScalar(
            std::string_view           name,
            const detail::ScalarValue* args,
            std::size_t                argumentCount,
            detail::ScalarKind         expectedResult
        );

        [[nodiscard]]
        Result<std::shared_ptr<detail::AsyncCallState>> CallScalarAsync(
            std::string_view           name,
            const detail::ScalarValue* args,
            std::size_t                argumentCount,
            detail::ScalarKind         expectedResult
        );

        [[nodiscard]]
        Result<void> ValidateScalarExport(
            std::string_view           name,
            const detail::ScalarValue* args,
            std::size_t                argumentCount,
            detail::ScalarKind         expectedResult
        ) const;

        friend class Program;
        friend class ExecutionDomain;
        friend class AsyncInstantiation;
        friend class detail::ModuleGraph;
    };
}

#endif
