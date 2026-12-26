#pragma once

#ifndef NEXUSWASM_INLINE_WASM_HEADER
#define NEXUSWASM_INLINE_WASM_HEADER

#include <cstddef>
#include <string>
#include <vector>

#include <nexuswasm/Service.hpp>

namespace nexus
{
    class Instance;

    struct InlineWasmLimits final
    {
        std::size_t maxDefinitions = 32;
        std::size_t maxTableSlots = 128;
    };

    // Ordered, explicitly authorized same-Store memory exports.
    // The Instance pointer is borrowed only during DefineInlineWasm().
    struct InlineWasmMemory final
    {
        const Instance* instance = nullptr;
        std::string     exportName;
    };

    struct InlineWasmDefinition final
    {
        // Result first, then ':' and parameters (i=i32, I=i64,
        // f=f32, F=f64, v=void result). Example: "i:ii".
        std::string                   signature;
        std::string                   body;
        std::vector<InlineWasmMemory> memories;
    };

    struct InlineWasmResources final
    {
        static ResourceId Definitions()
        {
            return ResourceId{ "nexus.inline.definitions" };
        }

        static ResourceId TableSlots()
        {
            return ResourceId{ "nexus.inline.table_slots" };
        }
    };

    struct InlineWasmStatistics final
    {
        std::size_t resolutions = 0;
        std::size_t compilations = 0;
        std::size_t compiledCacheHits = 0;
        std::size_t instantiations = 0;
        std::size_t instanceCacheHits = 0;
        std::size_t tableInstallations = 0;
        std::size_t tableCacheHits = 0;
    };
}

#endif
