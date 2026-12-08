#pragma once

#ifndef NEXUSWASM_MODULE_METADATA_HEADER
#define NEXUSWASM_MODULE_METADATA_HEADER

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <wasmtime.h>

namespace nexus::detail
{
    struct FunctionSignature final
    {
        std::vector<wasm_valkind_t> parameters;
        std::vector<wasm_valkind_t> results;
    };

    struct MemoryType final
    {
        std::uint64_t                minimum = 0;
        std::optional<std::uint64_t> maximum;
        std::uint8_t                 pageSizeLog2 = 0;
        bool                         is64 = false;
        bool                         shared = false;
    };

    struct ModuleImportInfo final
    {
        std::string module;
        std::string name;

        wasm_externkind_t kind{};

        FunctionSignature functionSignature;
        MemoryType        memoryType;
    };

    struct ModuleExportInfo final
    {
        std::string name;

        wasm_externkind_t kind{};

        FunctionSignature functionSignature;
        MemoryType        memoryType;
    };

    struct ModuleMetadata final
    {
        std::vector<ModuleImportInfo> imports;
        std::vector<ModuleExportInfo> exports;
    };

    [[nodiscard]]
    ModuleMetadata InspectModule(const wasmtime_module_t* module);

    [[nodiscard]]
    bool IsSimpleFunctionSignature(const FunctionSignature& signature) noexcept;

    [[nodiscard]]
    bool FunctionSignatureEqual(
        const FunctionSignature& lhs,
        const FunctionSignature& rhs
    ) noexcept;

    [[nodiscard]]
    std::string FormatFunctionSignature(const FunctionSignature& signature);
}

#endif
