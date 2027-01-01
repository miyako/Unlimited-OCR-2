cmake_minimum_required(VERSION 3.24)
project(unlimitedocr2_cli VERSION 21.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(MSVC)
    # MSVC only exposes <stdatomic.h>/_Atomic in C11 mode with the
    # experimental atomics flag; CMAKE_C_STANDARD does not map to /std:c11
    # for the upstream C sources.
    add_compile_options(
        $<$<COMPILE_LANGUAGE:C>:/std:c11>
        $<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics>)
endif()

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS" FORCE)
    enable_language(OBJC)
endif()

set(UOCR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../engine/upstream")
set(UOCR_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(UOCR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${UOCR_ROOT}" "${CMAKE_BINARY_DIR}/uocr_upstream")

# The upstream `unlimitedocr` shared library is a thin wrapper around
# uocr_api.c + uocr_core + uocr_metal. We link those statically instead so the
# CLI ships as a single signed executable.
add_library(uocr_api STATIC "${UOCR_ROOT}/src/core/uocr_api.c")
target_include_directories(uocr_api
    PUBLIC "${UOCR_ROOT}/include"
    PRIVATE "${UOCR_ROOT}/src")
# Static consumption of the public C API: dllexport everywhere keeps references
# as direct symbols instead of dllimport __imp_ aliases that a static link
# cannot resolve.
target_compile_definitions(uocr_api PUBLIC UOCR_BUILDING_SHARED=1)
target_link_libraries(uocr_api PUBLIC uocr_core)
if(TARGET uocr_metal)
    target_link_libraries(uocr_api PUBLIC uocr_metal)
endif()
set_target_properties(uocr_api PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    # The pinned upstream C sources use C11 features MSVC lacks
    # (_Thread_local, max_align_t, _Static_assert); shim them for the
    # upstream C targets only.
    set(UOCR_MSC_COMPAT "${CMAKE_CURRENT_SOURCE_DIR}/../engine/compat/uocr_msvc.h")
    foreach(_uocr_c_target uocr_core uocr_api)
        if(TARGET ${_uocr_c_target})
            target_compile_options(${_uocr_c_target} PRIVATE "/FI${UOCR_MSC_COMPAT}")
        endif()
    endforeach()
endif()

# Rust tokenizer staticlib (HF tokenizers C ABI).
find_program(UOCR_CARGO cargo)
if(NOT UOCR_CARGO)
    message(FATAL_ERROR "cargo is required to build the tokenizer staticlib")
endif()
set(UOCR_TOKENIZER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../engine/tokenizer")
set(UOCR_TOKENIZER_TARGET "${CMAKE_BINARY_DIR}/tokenizer")
if(APPLE)
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")
    endif()
    # Map each requested slice to its Rust target triple.
    set(UOCR_TOKENIZER_TRIPLES "")
    foreach(_arch IN LISTS CMAKE_OSX_ARCHITECTURES)
        if(_arch STREQUAL "arm64")
            list(APPEND UOCR_TOKENIZER_TRIPLES "aarch64-apple-darwin")
        elseif(_arch STREQUAL "x86_64")
            list(APPEND UOCR_TOKENIZER_TRIPLES "x86_64-apple-darwin")
        else()
            message(FATAL_ERROR "unsupported macOS architecture for tokenizer: ${_arch}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES UOCR_TOKENIZER_TRIPLES)
endif()
if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES "arm64" AND
   CMAKE_OSX_ARCHITECTURES MATCHES "x86_64")
    # Universal CLI: build the tokenizer for both slices and lipo them.
    set(UOCR_TOKENIZER_LIB "${UOCR_TOKENIZER_TARGET}/libuocr_tokenizer-universal.a")
    add_custom_command(
        OUTPUT "${UOCR_TOKENIZER_LIB}"
        COMMAND "${CMAKE_COMMAND}" -E env
            "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            "${UOCR_CARGO}" build --release --locked
            --manifest-path "${UOCR_TOKENIZER_DIR}/Cargo.toml"
            --target-dir "${UOCR_TOKENIZER_TARGET}/arm64"
            --target aarch64-apple-darwin
        COMMAND "${CMAKE_COMMAND}" -E env
            "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            "${UOCR_CARGO}" build --release --locked
            --manifest-path "${UOCR_TOKENIZER_DIR}/Cargo.toml"
            --target-dir "${UOCR_TOKENIZER_TARGET}/x86_64"
            --target x86_64-apple-darwin
        COMMAND lipo -create
            "${UOCR_TOKENIZER_TARGET}/arm64/aarch64-apple-darwin/release/libuocr_tokenizer.a"
            "${UOCR_TOKENIZER_TARGET}/x86_64/x86_64-apple-darwin/release/libuocr_tokenizer.a"
            -output "${UOCR_TOKENIZER_LIB}"
        WORKING_DIRECTORY "${UOCR_TOKENIZER_DIR}"
        COMMENT "Building universal uocr_tokenizer staticlib"
        VERBATIM)
elseif(APPLE)
    set(_tok_triple "${UOCR_TOKENIZER_TRIPLES}")
    set(UOCR_TOKENIZER_LIB "${UOCR_TOKENIZER_TARGET}/${_tok_triple}/release/libuocr_tokenizer.a")
    add_custom_command(
        OUTPUT "${UOCR_TOKENIZER_LIB}"
        COMMAND "${CMAKE_COMMAND}" -E env
            "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            "${UOCR_CARGO}" build --release --locked
            --manifest-path "${UOCR_TOKENIZER_DIR}/Cargo.toml"
            --target-dir "${UOCR_TOKENIZER_TARGET}"
            --target "${_tok_triple}"
        WORKING_DIRECTORY "${UOCR_TOKENIZER_DIR}"
        COMMENT "Building uocr_tokenizer staticlib (${_tok_triple})"
        VERBATIM)
elseif(WIN32 AND MSVC)
    # windows-msvc is the host triple on the windows-2022 runner: no explicit
    # --target is needed and the staticlib's /DEFAULTLIB records resolve Rust
    # std imports through the MSVC linker.
    set(UOCR_TOKENIZER_LIB "${UOCR_TOKENIZER_TARGET}/release/uocr_tokenizer.lib")
    add_custom_command(
        OUTPUT "${UOCR_TOKENIZER_LIB}"
        COMMAND "${UOCR_CARGO}" build --release --locked
            --manifest-path "${UOCR_TOKENIZER_DIR}/Cargo.toml"
            --target-dir "${UOCR_TOKENIZER_TARGET}"
        WORKING_DIRECTORY "${UOCR_TOKENIZER_DIR}"
        COMMENT "Building uocr_tokenizer staticlib (windows-msvc)"
        VERBATIM)
elseif(WIN32)
    set(UOCR_TOKENIZER_LIB "${UOCR_TOKENIZER_TARGET}/x86_64-pc-windows-gnu/release/libuocr_tokenizer.a")
    add_custom_command(
        OUTPUT "${UOCR_TOKENIZER_LIB}"
        COMMAND "${CMAKE_COMMAND}" -E env
            "CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER=${CMAKE_C_COMPILER}"
            "${UOCR_CARGO}" build --release --locked
            --manifest-path "${UOCR_TOKENIZER_DIR}/Cargo.toml"
            --target-dir "${UOCR_TOKENIZER_TARGET}"
            --target x86_64-pc-windows-gnu
        WORKING_DIRECTORY "${UOCR_TOKENIZER_DIR}"
        COMMENT "Building uocr_tokenizer staticlib (windows-gnu)"
        VERBATIM)
else()
    set(UOCR_TOKENIZER_LIB "${UOCR_TOKENIZER_TARGET}/release/libuocr_tokenizer.a")
    add_custom_command(
        OUTPUT "${UOCR_TOKENIZER_LIB}"
        COMMAND "${UOCR_CARGO}" build --release --locked
            --manifest-path "${UOCR_TOKENIZER_DIR}/Cargo.toml"
            --target-dir "${UOCR_TOKENIZER_TARGET}"
        WORKING_DIRECTORY "${UOCR_TOKENIZER_DIR}"
        COMMENT "Building uocr_tokenizer staticlib"
        VERBATIM)
endif()
add_custom_target(uocr_tokenizer_build DEPENDS "${UOCR_TOKENIZER_LIB}")
add_library(uocr_tokenizer STATIC IMPORTED)
set_target_properties(uocr_tokenizer PROPERTIES
    IMPORTED_LOCATION "${UOCR_TOKENIZER_LIB}"
    INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/../engine/include")
if(WIN32)
    # Rust std references WaitOnAddress/WakeByAddress* (Synchronization.lib)
    # and Nt*/RtlNtStatusToDosError (ntdll.lib); binding them to the
    # tokenizer archive keeps them after it at link time on every Windows
    # toolchain.
    set_target_properties(uocr_tokenizer PROPERTIES
        INTERFACE_LINK_LIBRARIES "ntdll;synchronization")
endif()
add_dependencies(uocr_tokenizer uocr_tokenizer_build)

# C++ engine: tokenizer shim, image preprocessing, frontend, layout parser,
# markdown and the RAII adapter over the upstream C ABI.
file(GLOB UOCR_ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../engine/src/*.cpp")
add_library(uocr_engine STATIC ${UOCR_ENGINE_SOURCES})
target_include_directories(uocr_engine
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../engine/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../engine/third_party"
        "${UOCR_ROOT}/include")
target_compile_features(uocr_engine PUBLIC cxx_std_17)
set_target_properties(uocr_engine PROPERTIES
    CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_link_libraries(uocr_engine PUBLIC uocr_api uocr_tokenizer)

add_executable(unlimitedocr_cli
    main.cpp
    src/protocol.cpp
    src/request.cpp
    src/runner.cpp)
target_include_directories(unlimitedocr_cli PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../engine/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../engine/third_party"
    "${UOCR_ROOT}/include")
target_compile_features(unlimitedocr_cli PRIVATE cxx_std_17)
set_target_properties(unlimitedocr_cli PROPERTIES
    OUTPUT_NAME unlimitedocr2
    CXX_EXTENSIONS OFF)
target_link_libraries(unlimitedocr_cli PRIVATE uocr_engine)

if(MSVC)
    target_compile_options(unlimitedocr_cli PRIVATE /utf-8)
elseif(MINGW)
    target_link_options(unlimitedocr_cli PRIVATE -municode)
endif()
