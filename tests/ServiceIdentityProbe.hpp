#pragma once

#ifndef NEXUSWASM_SERVICE_IDENTITY_PROBE_HEADER
#define NEXUSWASM_SERVICE_IDENTITY_PROBE_HEADER

#include <nexuswasm/Service.hpp>

#if defined(_WIN32)
    #if defined(NEXUSWASM_SERVICE_PROBE_BUILD)
        #define NEXUSWASM_SERVICE_PROBE_API __declspec(dllexport)
    #else
        #define NEXUSWASM_SERVICE_PROBE_API __declspec(dllimport)
    #endif
#else
    #define NEXUSWASM_SERVICE_PROBE_API __attribute__((visibility("default")))
#endif

namespace nexus::test
{
    [[nodiscard]]
    NEXUSWASM_SERVICE_PROBE_API ServiceId ServiceIdentityFromSharedLibrary();
}

#endif
