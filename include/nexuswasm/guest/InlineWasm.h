#pragma once

#ifndef NEXUSWASM_GUEST_INLINE_WASM_HEADER
#define NEXUSWASM_GUEST_INLINE_WASM_HEADER

#if !defined(__wasm32__) || !defined(__clang__)
#error "NEXUS_WASM requires the clang wasm32 function-pointer ABI."
#endif

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Link with --export-memory, --export-table and --growable-table.
__attribute__((import_module("nexus.inline.v1"), import_name("resolve")))
uint32_t nexus_wasm_resolve(
    const char* signature,
    uint32_t    signatureSize,
    const char* body,
    uint32_t    bodySize
);

#ifdef __cplusplus
}
#endif

// C99/C++ explicit signature variant. Type is a function-pointer typedef.
#define NEXUS_WASM_C(Type, Signature, ...) \
    ((Type)(uintptr_t)nexus_wasm_resolve( \
        (Signature), \
        (uint32_t)(sizeof(Signature) - 1), \
        #__VA_ARGS__, \
        (uint32_t)(sizeof(#__VA_ARGS__) - 1) \
    ))

#ifdef __cplusplus

#include <type_traits>

namespace nexus::guest::detail
{
    template<typename T>
    constexpr char ScalarCode()
    {
        if constexpr (std::is_same_v<T, void>)
        {
            return 'v';
        }
        else if constexpr (std::is_pointer_v<T>)
        {
            return 'i';
        }
        else if constexpr (std::is_same_v<T, float>)
        {
            return 'f';
        }
        else if constexpr (std::is_same_v<T, double>)
        {
            return 'F';
        }
        else if constexpr (std::is_integral_v<T> && sizeof(T) == 4)
        {
            return 'i';
        }
        else if constexpr (std::is_integral_v<T> && sizeof(T) == 8)
        {
            return 'I';
        }
        else
        {
            static_assert(
                !std::is_same_v<T, T>,
                "NEXUS_WASM supports only wasm32 pointers, 32/64-bit integers, f32/f64 and void returns."
            );
        }
    }

    template<typename T>
    struct InlineFunction;

    template<typename R, typename... A>
    struct InlineFunction<R(*)(A...)>
    {
        static_assert(sizeof...(A) <= 16, "NEXUS_WASM supports at most 16 parameters.");

        inline static constexpr char signature[] = { ScalarCode<R>(), ':', ScalarCode<A>()..., '\0' };

        static R(*Resolve(const char* body, uint32_t size))(A...)
        {
            return reinterpret_cast<R(*)(A...)>(
                static_cast<uintptr_t>(
                    nexus_wasm_resolve(signature, sizeof(signature) - 1, body, size)
                )
            );
        }
    };
}

#define NEXUS_WASM(Type, ...) \
    (::nexus::guest::detail::InlineFunction<Type>::Resolve( \
        #__VA_ARGS__, \
        (uint32_t)(sizeof(#__VA_ARGS__) - 1) \
    ))

#endif

#endif
