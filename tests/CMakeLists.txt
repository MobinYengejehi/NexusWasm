# ------------------------------------------------------------
# Version tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_version_tests

    VersionTests.cpp
)

target_link_libraries(
    nexuswasm_version_tests

    PRIVATE

    NexusWasm::NexusWasm
)

target_compile_definitions(
    nexuswasm_version_tests

    PRIVATE

    NEXUSWASM_EXPECTED_VERSION="${PROJECT_VERSION}"

    NEXUSWASM_EXPECTED_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    NEXUSWASM_EXPECTED_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    NEXUSWASM_EXPECTED_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)

target_compile_features(
    nexuswasm_version_tests

    PRIVATE

    cxx_std_17
)

set_target_properties(
    nexuswasm_version_tests

    PROPERTIES

    CXX_EXTENSIONS OFF

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(
    nexuswasm_version_tests
)

add_test(
    NAME
        nexuswasm.version

    COMMAND
        nexuswasm_version_tests
)

# ------------------------------------------------------------
# Runtime architecture tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_runtime_architecture_tests

    RuntimeArchitectureTests.cpp
)

target_link_libraries(
    nexuswasm_runtime_architecture_tests

    PRIVATE

    NexusWasm::NexusWasm
)

target_compile_features(
    nexuswasm_runtime_architecture_tests

    PRIVATE

    cxx_std_17
)

set_target_properties(
    nexuswasm_runtime_architecture_tests

    PROPERTIES

    CXX_EXTENSIONS OFF

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(
    nexuswasm_runtime_architecture_tests
)

add_test(
    NAME
        nexuswasm.runtime_architecture

    COMMAND
        nexuswasm_runtime_architecture_tests
)

# ------------------------------------------------------------
# Module graph tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_module_graph_tests

    ModuleGraphTests.cpp
    TestWat.cpp
)

target_include_directories(
    nexuswasm_module_graph_tests

    PRIVATE

    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(
    nexuswasm_module_graph_tests
    PRIVATE
    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/module_graph"
)

target_link_libraries(
    nexuswasm_module_graph_tests

    PRIVATE

    NexusWasm::NexusWasm

    # Used only by TestWat.cpp for wasmtime_wat2wasm().
    NexusWasm::Wasmtime
)

target_compile_features(
    nexuswasm_module_graph_tests

    PRIVATE

    cxx_std_17
)

set_target_properties(
    nexuswasm_module_graph_tests

    PROPERTIES

    CXX_EXTENSIONS OFF

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(
    nexuswasm_module_graph_tests
)

add_test(
    NAME
        nexuswasm.module_graph

    COMMAND
        nexuswasm_module_graph_tests
)

# ------------------------------------------------------------
# Native async tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_async_tests

    AsyncTests.cpp
    TestWat.cpp
)

target_include_directories(
    nexuswasm_async_tests

    PRIVATE

    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(
    nexuswasm_async_tests

    PRIVATE

    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/async"
)

target_link_libraries(
    nexuswasm_async_tests

    PRIVATE

    NexusWasm::NexusWasm

    # TestWat.cpp uses wasmtime_wat2wasm().
    NexusWasm::Wasmtime
)

target_compile_features(
    nexuswasm_async_tests

    PRIVATE

    cxx_std_17
)

set_target_properties(
    nexuswasm_async_tests

    PROPERTIES

    CXX_EXTENSIONS OFF

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(
    nexuswasm_async_tests
)

add_test(
    NAME
        nexuswasm.native_async

    COMMAND
        nexuswasm_async_tests
)

# ------------------------------------------------------------
# Standard memory linking tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_memory_tests

    MemoryTests.cpp
    TestWat.cpp
)

target_include_directories(
    nexuswasm_memory_tests

    PRIVATE

    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(
    nexuswasm_memory_tests
    PRIVATE
    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/memory"
)

target_link_libraries(
    nexuswasm_memory_tests

    PRIVATE

    NexusWasm::NexusWasm

    # Used only by TestWat.cpp for wasmtime_wat2wasm().
    NexusWasm::Wasmtime
)

target_compile_features(nexuswasm_memory_tests PRIVATE cxx_std_17)

set_target_properties(
    nexuswasm_memory_tests

    PROPERTIES

    CXX_EXTENSIONS OFF

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(nexuswasm_memory_tests)

add_test(NAME nexuswasm.memory COMMAND nexuswasm_memory_tests)

# ------------------------------------------------------------
# Service foundation tests
# ------------------------------------------------------------

add_library(
    nexuswasm_service_identity_probe
    SHARED

    ServiceIdentityProbe.cpp
)

target_link_libraries(
    nexuswasm_service_identity_probe

    PRIVATE

    NexusWasm::NexusWasm
)

target_compile_definitions(
    nexuswasm_service_identity_probe

    PRIVATE

    NEXUSWASM_SERVICE_PROBE_BUILD
)

target_compile_features(nexuswasm_service_identity_probe PRIVATE cxx_std_17)

set_target_properties(
    nexuswasm_service_identity_probe

    PROPERTIES

    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"

    LIBRARY_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/lib"
)

nexuswasm_enable_warnings(nexuswasm_service_identity_probe)

add_executable(
    nexuswasm_service_tests

    ServiceTests.cpp
)

target_link_libraries(
    nexuswasm_service_tests

    PRIVATE

    NexusWasm::NexusWasm
    nexuswasm_service_identity_probe
    Threads::Threads
)

target_compile_features(nexuswasm_service_tests PRIVATE cxx_std_17)

set_target_properties(
    nexuswasm_service_tests

    PROPERTIES

    CXX_EXTENSIONS OFF

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(nexuswasm_service_tests)

add_test(NAME nexuswasm.services COMMAND nexuswasm_service_tests)
set_tests_properties(nexuswasm.services PROPERTIES TIMEOUT 30)

# ------------------------------------------------------------
# Built-in providers and resource governance tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_provider_governance_tests

    ProviderGovernanceTests.cpp
)

target_link_libraries(
    nexuswasm_provider_governance_tests

    PRIVATE

    NexusWasm::NexusWasm
    Threads::Threads
)

target_compile_features(nexuswasm_provider_governance_tests PRIVATE cxx_std_17)

set_target_properties(
    nexuswasm_provider_governance_tests

    PROPERTIES

    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(nexuswasm_provider_governance_tests)
add_test(NAME nexuswasm.provider_governance COMMAND nexuswasm_provider_governance_tests)
set_tests_properties(nexuswasm.provider_governance PROPERTIES TIMEOUT 30)

# ------------------------------------------------------------
# Service runtime integration tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_service_integration_tests

    ServiceIntegrationTests.cpp
    TestWat.cpp
)

target_include_directories(
    nexuswasm_service_integration_tests

    PRIVATE

    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(
    nexuswasm_service_integration_tests

    PRIVATE

    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/async"
)

target_link_libraries(
    nexuswasm_service_integration_tests

    PRIVATE

    NexusWasm::NexusWasm

    # TestWat.cpp uses wasmtime_wat2wasm().
    NexusWasm::Wasmtime
)

target_compile_features(nexuswasm_service_integration_tests PRIVATE cxx_std_17)

set_target_properties(
    nexuswasm_service_integration_tests

    PROPERTIES

    CXX_EXTENSIONS OFF

    RUNTIME_OUTPUT_DIRECTORY
        "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(nexuswasm_service_integration_tests)

add_test(NAME nexuswasm.service_integration COMMAND nexuswasm_service_integration_tests)
set_tests_properties(nexuswasm.service_integration PROPERTIES TIMEOUT 30)

# ------------------------------------------------------------
# WASI Preview 1 tests
# ------------------------------------------------------------

add_executable(
    nexuswasm_wasi_memory_tests

    WasiMemoryTests.cpp
)

target_include_directories(nexuswasm_wasi_memory_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(nexuswasm_wasi_memory_tests PRIVATE NexusWasm::NexusWasm)
target_compile_features(nexuswasm_wasi_memory_tests PRIVATE cxx_std_17)

set_target_properties(
    nexuswasm_wasi_memory_tests

    PROPERTIES

    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(nexuswasm_wasi_memory_tests)
add_test(NAME nexuswasm.wasi_memory COMMAND nexuswasm_wasi_memory_tests)

add_executable(
    nexuswasm_wasi_services_tests

    WasiServicesTests.cpp
)

target_link_libraries(nexuswasm_wasi_services_tests PRIVATE NexusWasm::NexusWasm)
target_compile_features(nexuswasm_wasi_services_tests PRIVATE cxx_std_17)
set_target_properties(
    nexuswasm_wasi_services_tests
    PROPERTIES
    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
nexuswasm_enable_warnings(nexuswasm_wasi_services_tests)
add_test(NAME nexuswasm.wasi_services COMMAND nexuswasm_wasi_services_tests)
set_tests_properties(nexuswasm.wasi_services PROPERTIES TIMEOUT 30)

add_executable(
    nexuswasm_wasi_tests

    WasiTests.cpp
    TestWat.cpp
)

target_compile_definitions(
    nexuswasm_wasi_tests

    PRIVATE

    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/wasi"
)

target_link_libraries(
    nexuswasm_wasi_tests

    PRIVATE

    NexusWasm::NexusWasm
    NexusWasm::Wasmtime
)

target_compile_features(nexuswasm_wasi_tests PRIVATE cxx_std_17)

set_target_properties(
    nexuswasm_wasi_tests

    PROPERTIES

    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

nexuswasm_enable_warnings(nexuswasm_wasi_tests)
add_test(NAME nexuswasm.wasi COMMAND nexuswasm_wasi_tests)
set_tests_properties(nexuswasm.wasi PROPERTIES TIMEOUT 30)

# ------------------------------------------------------------
# Standard C++ guest built with WASI SDK 34 (opt-in dependency)
# ------------------------------------------------------------

set(NEXUSWASM_WASI_SDK_ROOT "$ENV{WASI_SDK_PATH}" CACHE PATH "Path to WASI SDK 34")

if(NEXUSWASM_WASI_SDK_ROOT)

    find_program(
        NEXUSWASM_WASI_CLANGXX
        NAMES clang++ clang++.exe
        PATHS "${NEXUSWASM_WASI_SDK_ROOT}/bin"
        NO_DEFAULT_PATH
        NO_CACHE
        REQUIRED
    )

    set(_wasi_sysroot "${NEXUSWASM_WASI_SDK_ROOT}/share/wasi-sysroot")
    if(NOT IS_DIRECTORY "${_wasi_sysroot}")
        message(FATAL_ERROR "WASI SDK sysroot not found: ${_wasi_sysroot}")
    endif()

    set(_guest_source "${PROJECT_SOURCE_DIR}/examples/wasi/guest/hello.cpp")
    set(_guest_binary "${CMAKE_CURRENT_BINARY_DIR}/wasi/hello.wasm")

    add_custom_command(
        OUTPUT "${_guest_binary}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/wasi"
        COMMAND "${NEXUSWASM_WASI_CLANGXX}"
            --target=wasm32-wasip1
            "--sysroot=${_wasi_sysroot}"
            -std=c++17
            -O2
            -fwasm-exceptions
            -mllvm
            -wasm-use-legacy-eh=false
            -Wl,--export-memory
            "${_guest_source}"
            -lunwind
            -o "${_guest_binary}"
        DEPENDS "${_guest_source}"
        VERBATIM
    )

    add_custom_target(nexuswasm_wasi_guest DEPENDS "${_guest_binary}")
    add_dependencies(nexuswasm_wasi_tests nexuswasm_wasi_guest)

    add_test(NAME nexuswasm.wasi_cpp COMMAND nexuswasm_wasi_tests "${_guest_binary}")
    set_tests_properties(nexuswasm.wasi_cpp PROPERTIES TIMEOUT 30)

    message(STATUS "NexusWasm WASI C++ guest test enabled: ${NEXUSWASM_WASI_SDK_ROOT}")

else()

    message(STATUS "NexusWasm WASI C++ guest test disabled (set NEXUSWASM_WASI_SDK_ROOT to WASI SDK 34 for Phase 10 acceptance)")

endif()


# ------------------------------------------------------------
# Cross-Program interoperability tests
# ------------------------------------------------------------

add_executable(nexuswasm_program_interop_tests ProgramInteropTests.cpp TestWat.cpp)
target_compile_definitions(nexuswasm_program_interop_tests PRIVATE
    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/interop")
target_link_libraries(nexuswasm_program_interop_tests PRIVATE
    NexusWasm::NexusWasm NexusWasm::Wasmtime Threads::Threads)
target_compile_features(nexuswasm_program_interop_tests PRIVATE cxx_std_17)
set_target_properties(nexuswasm_program_interop_tests PROPERTIES
    CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nexuswasm_enable_warnings(nexuswasm_program_interop_tests)
add_test(NAME nexuswasm.program_interop COMMAND nexuswasm_program_interop_tests)
set_tests_properties(nexuswasm.program_interop PROPERTIES TIMEOUT 30)

# Phase 12: inline Wasm resolver and real C/C++ wasm32 function pointers.
add_executable(nexuswasm_inline_wasm_tests InlineWasmTests.cpp)
target_link_libraries(nexuswasm_inline_wasm_tests PRIVATE
    NexusWasm::NexusWasm NexusWasm::Wasmtime Threads::Threads)
target_compile_features(nexuswasm_inline_wasm_tests PRIVATE cxx_std_17)
set_target_properties(nexuswasm_inline_wasm_tests PROPERTIES
    CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nexuswasm_enable_warnings(nexuswasm_inline_wasm_tests)
add_test(NAME nexuswasm.inline_wasm COMMAND nexuswasm_inline_wasm_tests)
set_tests_properties(nexuswasm.inline_wasm PROPERTIES TIMEOUT 30)

if(NEXUSWASM_WASI_SDK_ROOT)
    foreach(_lang IN ITEMS c cpp)
        if(_lang STREQUAL "c")
            set(_standard c11)
            set(_driver_lang c)
        else()
            set(_standard c++17)
            set(_driver_lang c++)
        endif()
        set(_source "${PROJECT_SOURCE_DIR}/examples/inline/guest/inline.${_lang}")
        set(_wasm "${CMAKE_CURRENT_BINARY_DIR}/wasi/inline_${_lang}.wasm")
        add_custom_command(OUTPUT "${_wasm}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/wasi"
            COMMAND "${NEXUSWASM_WASI_CLANGXX}" --target=wasm32-wasip1
                "--sysroot=${_wasi_sysroot}" -x "${_driver_lang}" "-std=${_standard}" -O2
                -nostdlib -Wl,--no-entry -Wl,--export-memory -Wl,--export-table -Wl,--growable-table
                "-I${PROJECT_SOURCE_DIR}/include" "${_source}" -o "${_wasm}"
            DEPENDS "${_source}" "${PROJECT_SOURCE_DIR}/include/nexuswasm/guest/InlineWasm.h"
            VERBATIM)
        add_custom_target(nexuswasm_inline_guest_${_lang} DEPENDS "${_wasm}")
        add_dependencies(nexuswasm_inline_wasm_tests nexuswasm_inline_guest_${_lang})
        add_test(NAME nexuswasm.inline_wasm_${_lang}
            COMMAND nexuswasm_inline_wasm_tests "${_wasm}")
        set_tests_properties(nexuswasm.inline_wasm_${_lang} PROPERTIES TIMEOUT 30)
    endforeach()
endif()

# Phase 13: portable memory VFS, governed Preview 1 calls and real libc/C++.
add_executable(nexuswasm_filesystem_tests FileSystemTests.cpp TestWat.cpp)
target_compile_definitions(nexuswasm_filesystem_tests PRIVATE
    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/filesystem")
target_link_libraries(nexuswasm_filesystem_tests PRIVATE
    NexusWasm::NexusWasm NexusWasm::Wasmtime Threads::Threads)
target_compile_features(nexuswasm_filesystem_tests PRIVATE cxx_std_17)
set_target_properties(nexuswasm_filesystem_tests PROPERTIES
    CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nexuswasm_enable_warnings(nexuswasm_filesystem_tests)
add_test(NAME nexuswasm.filesystem COMMAND nexuswasm_filesystem_tests)
set_tests_properties(nexuswasm.filesystem PROPERTIES TIMEOUT 30)

if(NEXUSWASM_WASI_SDK_ROOT)
    set(_source "${PROJECT_SOURCE_DIR}/examples/filesystem/guest/filesystem.cpp")
    set(_wasm "${CMAKE_CURRENT_BINARY_DIR}/wasi/filesystem.wasm")
    add_custom_command(OUTPUT "${_wasm}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/wasi"
        COMMAND "${NEXUSWASM_WASI_CLANGXX}" --target=wasm32-wasip1
            "--sysroot=${_wasi_sysroot}" -std=c++17 -O2
            -fwasm-exceptions -mllvm -wasm-use-legacy-eh=false -Wl,--export-memory
            "${_source}" -lunwind -o "${_wasm}"
        DEPENDS "${_source}"
        VERBATIM)
    add_custom_target(nexuswasm_filesystem_guest DEPENDS "${_wasm}")
    add_dependencies(nexuswasm_filesystem_tests nexuswasm_filesystem_guest)
    add_test(NAME nexuswasm.filesystem_cpp COMMAND nexuswasm_filesystem_tests "${_wasm}")
    set_tests_properties(nexuswasm.filesystem_cpp PROPERTIES TIMEOUT 30)
endif()

# Phase 13.5: hierarchical bindings, real native filesystem and route ACLs.
add_executable(nexuswasm_native_filesystem_tests NativeFileSystemTests.cpp TestWat.cpp)
target_compile_definitions(nexuswasm_native_filesystem_tests PRIVATE
    NEXUSWASM_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/filesystem")
target_link_libraries(nexuswasm_native_filesystem_tests PRIVATE
    NexusWasm::NexusWasm NexusWasm::Wasmtime Threads::Threads)
target_compile_features(nexuswasm_native_filesystem_tests PRIVATE cxx_std_17)
set_target_properties(nexuswasm_native_filesystem_tests PROPERTIES
    CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nexuswasm_enable_warnings(nexuswasm_native_filesystem_tests)
add_test(NAME nexuswasm.native_filesystem COMMAND nexuswasm_native_filesystem_tests)
set_tests_properties(nexuswasm.native_filesystem PROPERTIES TIMEOUT 30)

if(NEXUSWASM_WASI_SDK_ROOT AND (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    set(_source "${PROJECT_SOURCE_DIR}/examples/filesystem/guest/native.cpp")
    set(_wasm "${CMAKE_CURRENT_BINARY_DIR}/wasi/native_filesystem.wasm")
    add_custom_command(OUTPUT "${_wasm}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/wasi"
        COMMAND "${NEXUSWASM_WASI_CLANGXX}" --target=wasm32-wasip1
            "--sysroot=${_wasi_sysroot}" -std=c++17 -O2
            -fwasm-exceptions -mllvm -wasm-use-legacy-eh=false -Wl,--export-memory
            "${_source}" -lunwind -o "${_wasm}"
        DEPENDS "${_source}"
        VERBATIM)
    add_custom_target(nexuswasm_native_filesystem_guest DEPENDS "${_wasm}")
    add_dependencies(nexuswasm_native_filesystem_tests nexuswasm_native_filesystem_guest)
    add_test(NAME nexuswasm.native_filesystem_cpp COMMAND nexuswasm_native_filesystem_tests "${_wasm}")
    set_tests_properties(nexuswasm.native_filesystem_cpp PROPERTIES TIMEOUT 30)
endif()
