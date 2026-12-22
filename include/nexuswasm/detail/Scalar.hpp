#pragma once

#ifndef NEXUSWASM_DETAIL_SCALER_HEADER
#define NEXUSWASM_DETAIL_SCALER_HEADER

#include <cstdint>
#include <type_traits>

namespace nexus::detail
{
    enum class ScalarKind: std::uint8_t
    {
        I32,
        I64,
        F32,
        F64
    };

    struct ScalarValue final
    {
        ScalarKind kind;

        union
        {
            std::int32_t i32;
            std::int64_t i64;

            float  f32;
            double f64;
        };
    };

    template<typename T>
    inline constexpr bool IsSupportedScalar = (
        std::is_same_v<T, std::int32_t> ||
        std::is_same_v<T, std::int64_t> ||
        std::is_same_v<T, float> ||
        std::is_same_v<T, double>
    );

    template<typename T>
    constexpr ScalarKind ScalarKindOf()
    {
        static_assert(IsSupportedScalar<T>, "Unsupported NexusWasm scalar type");

        if constexpr(std::is_same_v<T, std::int32_t>)
        {
            return ScalarKind::I32;
        }
        else if constexpr(std::is_same_v<T, std::int64_t>)
        {
            return ScalarKind::I64;
        }
        else if constexpr(std::is_same_v<T, float>)
        {
            return ScalarKind::F32;
        }
        else
        {
            return ScalarKind::F64;
        }
    }

    template<typename T>
    ScalarValue PackScalar(const T value)
    {
        using Type = std::decay_t<T>;
        static_assert(IsSupportedScalar<Type>, "Unsupported NexusWasm scalar argument");

        ScalarValue result{};
        result.kind = ScalarKindOf<Type>();

        if constexpr(std::is_same_v<Type, std::int32_t>)
        {
            result.i32 = value;
        }
        else if constexpr(std::is_same_v<Type, std::int64_t>)
        {
            result.i64 = value;
        }
        else if constexpr(std::is_same_v<Type, float>)
        {
            result.f32 = value;
        }
        else
        {
            result.f64 = value;
        }

        return result;
    }

    template<typename T>
    T UnpackScalar(const ScalarValue& value)
    {
        static_assert(IsSupportedScalar<T>, "Unsupported NexusWasm scalar result");

        if constexpr(std::is_same_v<T, std::int32_t>)
        {
            return value.i32;
        }
        else if constexpr(std::is_same_v<T, std::int64_t>)
        {
            return value.i64;
        }
        else if constexpr(std::is_same_v<T, float>)
        {
            return value.f32;
        }
        else
        {
            return value.f64;
        }
    }
}

#endif
