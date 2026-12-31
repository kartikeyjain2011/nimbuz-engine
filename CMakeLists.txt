# NimbusStream C++ SDK — Root Build Configuration
# AMD ref: .amd-sdk-ref/CMakeLists.txt (StreamingSDK)
#
# Builds the NimbusStream SDK library + sample applications.
# GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
# Transport: WebRTC (libdatachannel) + WebSocket + QUIC
# Encryption: mbedTLS (AES-256-GCM, ECDH X25519)
# Platforms: Linux (primary, OCI bare-metal GPU hosts), Windows
#
# Usage:
#   mkdir build && cd build
#   cmake .. -DCMAKE_BUILD_TYPE=Release
#   cmake --build . -j$(nproc)
#
# MIT License — Copyright (c) 2025 NimbusPlay

cmake_minimum_required(VERSION 3.16)

project(NimbusStreamSDK
    VERSION 1.3.0
    LANGUAGES CXX C
    DESCRIPTION "NimbusStream C++ Streaming SDK — NVIDIA GPU cloud gaming"
)

# ── C++ Standard ──────────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ── Compiler flags ────────────────────────────────────────────────────────
if(MSVC)
    # _WIN32_WINNT/WINVER 0x0A00 (Windows 10): required so <windows.h> exposes the
    # Pointer Input API (POINTER_TOUCH_INFO, POINTER_FLAG_*, InitializeTouchInjection,
    # InjectTouchInput) used by WinTouchInjector — these are gated behind >= 0x0602 (Win8).
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4 /permissive- /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WINSOCK_DEPRECATED_NO_WARNINGS /D_CRT_SECURE_NO_WARNINGS /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00")
    # MSVC warning baseline — mirror the GCC/Clang AMD-1:1 suppressions below so
    # Windows and Linux behave identically. The GCC branch disables
    # -Wno-unused-parameter / -Wno-unused / -Wno-sign-compare / -Wno-type-limits
    # etc.; these are their MSVC /W4 equivalents. We keep /W4 (real issues still
    # surface) but silence the same benign categories:
    #   C4100 unreferenced formal parameter      (== -Wno-unused-parameter)
    #   C4189 local var initialized but unused    (== -Wno-unused)
    #   C4505 unreferenced local function removed (== -Wno-unused-function)
    #   C4244/C4245/C4267 integral conversions    (== -Wno-conversion/sign)
    #   C4389/C4018 signed/unsigned mismatch      (== -Wno-sign-compare)
    #   C4456/C4457/C4458/C4459 name hiding/shadow(== -Wno-shadow family)
    #   C4805 unsafe bool/gboolean mix in '=='/'!='(GLib gboolean is int)
    # These largely originate in vendored NVIDIA NvCodec headers and interface
    # stubs with intentionally-unused virtual-override parameters.
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /wd4100 /wd4189 /wd4505 /wd4244 /wd4245 /wd4267 /wd4389 /wd4018 /wd4456 /wd4457 /wd4458 /wd4459 /wd4805")
    # GStreamer's official MSVC binaries link the DYNAMIC CRT (/MD). The WebRTC
    # engine (webrtcbin) is now GStreamer, so the whole SDK must use the dynamic
    # runtime to avoid CRT mismatches. vcpkg must use the x64-windows (dynamic)
    # triplet to match. (Was /MT static for the old libdatachannel/static build.)
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} /MDd /ZI")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /MD /O2 /GL")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # AMD SDK 1:1 base flags (verified from .amd-sdk-ref/CMakeLists.txt line 34):
    #   -Wno-register -Werror -Wall -Wextra -Wno-unknown-pragmas -Wno-reorder
    #   -Wno-unused -Wno-switch -Wno-sign-compare -Wno-missing-field-initializers
    #   -Wno-nonnull -Wno-overloaded-virtual -Wno-deprecated-declarations
    #   -Wno-type-limits -Wno-free-nonheap-object -Wno-maybe-uninitialized
    #
    # Documented deviations from AMD (required for our NVIDIA stack):
    #   -Wno-catch-value: NVIDIA NvCodecSDK NvCodecUtils.h line 201 catches
    #                     std::bad_alloc by value. This is NVIDIA's code, not ours.
    #   -Wno-unused-parameter: more prevalent in our codebase (callbacks)
    #   -Wno-int-in-bool-context: triggered by some third-party headers
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wno-register -Wall -Wextra -Wno-unknown-pragmas -Wno-reorder -Wno-unused -Wno-unused-parameter -Wno-switch -Wno-sign-compare -Wno-missing-field-initializers -Wno-nonnull -Wno-overloaded-virtual -Wno-deprecated-declarations -Wno-type-limits -Wno-maybe-uninitialized -Wno-catch-value")
    if(NOT ANDROID)
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Werror")
    endif()
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O2")
endif()

# ── Output directories ────────────────────────────────────────────────────
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# ── Solution folders (IDE) ────────────────────────────────────────────────
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# ── CUDA (optional — for NvFBC/NVENC zero-copy) ──────────────────────────
find_package(CUDAToolkit QUIET)
if(CUDAToolkit_FOUND)
    message(STATUS "CUDA ${CUDAToolkit_VERSION} found at ${CUDAToolkit_LIBRARY_DIR}")
    set(NSDK_HAS_CUDA ON)
else()
    message(STATUS "CUDA not found — GPU capture/encode will use stub implementations")
    set(NSDK_HAS_CUDA OFF)
endif()

# ── mbedTLS ───────────────────────────────────────────────────────────────
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mbedtls-custom/CMakeLists.txt")
    add_subdirectory(mbedtls-custom)
    message(STATUS "Using vendored mbedtls-custom")
else()
    find_package(MbedTLS QUIET)
    if(MbedTLS_FOUND)
        message(STATUS "Using system mbedTLS")
    else()
        message(WARNING "mbedTLS not found — encryption will not build")
    endif()
endif()

# ── SDK library ───────────────────────────────────────────────────────────
add_subdirectory(sdk)

# ── Nimbus DualSense controller platform (Phase 1: capture + parse) ───────
# Independent of nsdk GLOB. Virtual HID / kernel work is a later phase.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/nimbus-dualsense/CMakeLists.txt")
    add_subdirectory(nimbus-dualsense)
endif()

# ── EOS ownership verifier (modules/nimbus-eos) ───────────────────────────
# Native in-VM Epic Online Services game-ownership verifier. OPT-IN and
# self-guarding: it only builds when the EOS SDK is actually staged, so a VM
# that doesn't have the SDK yet keeps building the rest of the SDK unchanged
# (never breaks the existing, working build). Enable with -DNSDK_BUILD_EOS=ON
# and point -DEOS_SDK_DIR=<sdk> (defaults to the repo's .eos-sdk-ref).
option(NSDK_BUILD_EOS "Build the native EOS ownership verifier (requires EOS SDK)" OFF)
if(NSDK_BUILD_EOS)
    if(NOT DEFINED EOS_SDK_DIR)
        if(DEFINED ENV{EOS_SDK_DIR})
            set(EOS_SDK_DIR "$ENV{EOS_SDK_DIR}")
        else()
            set(EOS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../.eos-sdk-ref")
        endif()
    endif()
    if(EXISTS "${EOS_SDK_DIR}/SDK/Include/eos_sdk.h")
        message(STATUS "EOS verifier: enabled (EOS_SDK_DIR=${EOS_SDK_DIR})")
        add_subdirectory(modules/nimbus-eos)
    else()
        message(WARNING "NSDK_BUILD_EOS=ON but EOS SDK not found at ${EOS_SDK_DIR}; skipping nimbus-eos")
    endif()
endif()

# ── Sample applications ───────────────────────────────────────────────────
option(NSDK_BUILD_SAMPLES "Build sample applications" ON)

if(NSDK_BUILD_SAMPLES)
    if(ANDROID)
        # Android client only
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/samples/NimbusStreamClient-Android/CMakeLists.txt")
            add_subdirectory(samples/NimbusStreamClient-Android)
        endif()
    else()
        # Desktop server + client
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/samples/NimbusStreamServer/CMakeLists.txt")
            add_subdirectory(samples/NimbusStreamServer)
            set_target_properties(NimbusStreamServer PROPERTIES FOLDER "samples")
        endif()
        # NimbusStreamClient is the NATIVE developer/test client (AMD's
        # SimpleStreamingClient equivalent). It hard-depends on:
        #   - transport-nimbus  (POSIX-socket custom UDP/TCP transport — the SDK
        #     CMake excludes transport-nimbus on Windows; it is Linux-only)
        #   - NVDEC / nvcuvid   (NvDecoder hardware decode)
        # On Windows the production client is the BROWSER (WebRTC), so the native
        # client is only built where its transport exists (Linux / Android dev).
        # Building it on Windows yields unresolved ClientTransportImpl + cuvid*
        # symbols. This mirrors the SDK's own platform gating of transport-nimbus.
        if(NOT WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/samples/NimbusStreamClient/CMakeLists.txt")
            add_subdirectory(samples/NimbusStreamClient)
            set_target_properties(NimbusStreamClient PROPERTIES FOLDER "samples")
        endif()
    endif()
endif()

# ── IDE grouping ──────────────────────────────────────────────────────────
if(TARGET nsdk)
    set_target_properties(nsdk PROPERTIES FOLDER "libs")
endif()
if(TARGET mbedtls-custom)
    set_target_properties(mbedtls-custom PROPERTIES FOLDER "libs")
endif()

# ── Summary ───────────────────────────────────────────────────────────────
message(STATUS "")
message(STATUS "NimbusStream SDK ${PROJECT_VERSION}")
message(STATUS "  Platform:    ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "  Compiler:    ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  Build type:  ${CMAKE_BUILD_TYPE}")
message(STATUS "  CUDA:        ${NSDK_HAS_CUDA}")
message(STATUS "  Samples:     ${NSDK_BUILD_SAMPLES}")
message(STATUS "")
