# SPDX-License-Identifier: GPL-3.0-only
# Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
# Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
# Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
# This notice goes before any other licence note in this file.

# NimbusStreamServer  --  Production WebRTC Streaming Server (libdatachannel)
#
# AMD ref: samples/RemoteDesktopServer/CMakeLists.txt
#   - Sample has its own project() (CMake allows nested project() in add_subdirectory)
#   - Lists only sample source files (not SDK sources)
#   - Links against ssdk (the SDK static library) + platform libs
#   - Top-level CMakeLists.txt calls add_subdirectory(samples/RemoteDesktopServer)
#
# Our pattern follows AMD 1:1:
#   - project(NimbusStreamServer)
#   - Lists only sample .cpp files
#   - Links against nsdk (our SDK static library, equivalent to AMD's ssdk)
#   - nsdk already contains ALL SDK sources (transport-webrtc, video, audio, etc.)
#     compiled via GLOB_RECURSE in sdk/CMakeLists.txt
#   - nsdk already links: libdatachannel, CUDA, libevdev, PulseAudio, X11, OpenSSL
#
# Build modes:
#   Subdirectory (production): top-level cmake -> add_subdirectory -> links nsdk
#   Standalone (dev):          cmake . (libdatachannel at /usr/local)
#
# MIT License  --  Copyright (c) 2025 NimbusPlay

cmake_minimum_required(VERSION 3.16)
project(NimbusStreamServer LANGUAGES C CXX)

# -- SessionManager static library ---------------------------------------------
# SessionManager.cpp uses <string>, <fstream>, <functional> from libstdc++.
# The Shiguredo m149 prebuilt libwebrtc.a headers corrupt GCC 12's std::size_t
# when -fpermissive is active. -fpermissive is required for WebRTC's
# port_interface.h:57 "changes meaning of Network" error in other TUs.
#
# Fix: compile SessionManager.cpp as a separate static library with NO
# -fpermissive and NO -fno-rtti, isolating it from WebRTC header pollution.
# This is a compilation-unit isolation pattern  --  the linker has no issue
# combining objects built with different flags.

add_library(session_mgr STATIC
    SessionManager.cpp
    SessionManager.h
)

# CRITICAL: session_mgr MUST NOT include any WebRTC or SDK paths.
# The Shiguredo m149 prebuilt libwebrtc headers redefine size_t via
# third_party/abseil-cpp/absl/base/config.h -> absl/base/options.h which
# under -fpermissive (or even with the WebRTC include paths visible to GCC 12)
# corrupts std::basic_string member resolution. The corruption manifests as:
#   "class std::__cxx11::basic_string<char> has no member named 'size'"
#   "class std::__cxx11::basic_string<char> has no member named 'capacity'"
#
# SessionManager.cpp only uses POSIX + libstdc++ headers. Its only include
# is SessionManager.h which lives in the same directory. No SDK headers needed.
target_include_directories(session_mgr PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_options(session_mgr PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wno-unused-parameter>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fPIC>
)

# Do NOT define _GLIBCXX_USE_CXX11_ABI=0 here. SessionManager doesn't cross
# the ABI boundary with libwebrtc (it never passes std::string to WebRTC code).
# It links into the final binary where the linker resolves nsdk symbols separately.
target_compile_definitions(session_mgr PRIVATE
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)

set(SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk")

# -- Source files (AMD pattern: only sample sources, not SDK) ------------------
# Platform sources selected at configure time (AMD: Win vs Linux RemoteDesktopServer).

set(SOURCE_FILES
    main.cpp
    ServerApp.cpp
    AVStreamer.cpp
)

set(HEADER_FILES
    ServerApp.h
    AVStreamer.h
    SessionManager.h
)

if(WIN32)
    list(APPEND SOURCE_FILES ServerAppWin.cpp)
    list(APPEND HEADER_FILES ServerAppWin.h)
else()
    list(APPEND SOURCE_FILES ServerAppLinux.cpp)
    list(APPEND HEADER_FILES ServerAppLinux.h)
endif()

# -- Executable ----------------------------------------------------------------
# Target name = NimbusStreamServer (matches top-level set_target_properties call)

add_executable(NimbusStreamServer ${SOURCE_FILES} ${HEADER_FILES})
if(WIN32)
    # DXGI capture must use physical desktop coordinates on every install path.
    target_sources(NimbusStreamServer PRIVATE NimbusStreamServer.manifest)
endif()

# -- Include directories -------------------------------------------------------
# nsdk exports its include dirs via PUBLIC, but sample code uses "sdk/..." style
# includes from ServerApp.cpp (e.g., #include "sdk/video/NvFBCCapture.h"), so we
# need the project root. Also add SDK subdirs for bare includes.

target_include_directories(NimbusStreamServer PRIVATE
    # Project root for "sdk/..." style includes (AMD pattern: ../../)
    # The sample TUs include SDK headers via full "sdk/..." paths
    # (e.g. #include "sdk/video/NvFBCCapture.h").
    "${CMAKE_CURRENT_SOURCE_DIR}/../.."

    # SDK root for SDK-internal rooted includes (e.g.
    # "transports/transport-common/ServerTransport.h", "util/QoS/QoS.h",
    # "video/Defines.h"). NOTE: we deliberately do NOT add the flat leaf
    # subdirectories (util/QoS, transports/transport-nimbus/messages/video,
    # etc.) on Windows — see the case-insensitive <qos.h> collision note below.
    # ${SDK_ROOT} itself exposes no bare "qos.h" (our QoS.h lives one level
    # deeper), so the Windows SDK <inaddr.h> -> <qos.h> resolves correctly to
    # the system header.
    "${SDK_ROOT}"
    "${SDK_ROOT}/transports/transport-common"
    "${SDK_ROOT}/transports/transport-webrtc"
)

# ── Linux-only bare include dirs ─────────────────────────────────────────────
# These flat SDK subdirectories are added ONLY on Linux. On Windows they cause a
# case-insensitive header collision: the Windows SDK <inaddr.h> does
# `#include <qos.h>`, and these dirs contain `QoS.h`
# (transport-nimbus/messages/video/QoS.h and util/QoS/QoS.h). MSVC resolves the
# system `<qos.h>` to our QoS.h, dragging in transport-nimbus/messages/Message.h
# → nlohmann/json.hpp (C1083). transport-nimbus is Linux-only anyway (excluded
# from the Windows SDK build). Linux filesystems are case-sensitive, so no
# collision there, and the Linux build needs these for its bare-style includes.
if(NOT WIN32)
    target_include_directories(NimbusStreamServer PRIVATE
        "${SDK_ROOT}"
        "${SDK_ROOT}/transports/transport-nimbus"
        "${SDK_ROOT}/transports/transport-nimbus/messages"
        "${SDK_ROOT}/transports/transport-nimbus/messages/service"
        "${SDK_ROOT}/transports/transport-nimbus/messages/video"
        "${SDK_ROOT}/transports/transport-nimbus/messages/audio"
        "${SDK_ROOT}/transports/transport-nimbus/messages/sensors"
        "${SDK_ROOT}/video"
        "${SDK_ROOT}/video/encoders"
        "${SDK_ROOT}/audio"
        "${SDK_ROOT}/audio/encoders"
        "${SDK_ROOT}/audio/decoders"
        "${SDK_ROOT}/audio/linux"
        "${SDK_ROOT}/controllers"
        "${SDK_ROOT}/controllers/server"
        "${SDK_ROOT}/controllers/server/lnx"
        "${SDK_ROOT}/controllers/tbls"
        "${SDK_ROOT}/net"
        "${SDK_ROOT}/util"
        "${SDK_ROOT}/util/encryption"
        "${SDK_ROOT}/util/pipeline"
        "${SDK_ROOT}/util/QoS"
        "${SDK_ROOT}/util/latency"
        "${SDK_ROOT}/util/stats"

        # libevdev (Arch Linux non-standard path)
        "/usr/include/libevdev-1.0"
    )
endif()

# -- Compile definitions ------------------------------------------------------
# nsdk exports WEBRTC_POSIX, WEBRTC_LINUX, NSDK_HAS_CUDA via PUBLIC.
#
# CXX11 ABI: libwebrtc at /opt/libwebrtc/linux-x64 is the Shiguredo prebuilt
# (m149.7827.0.0, ubuntu-22.04_x86_64). Chromium/WebRTC builds with the OLD ABI
# by default (use_custom_libcxx=false in their gn args still produces old ABI).
# Confirmed: `nm libwebrtc_full.a | grep -c __cxx11` = 0 (old ABI).
#
# We MUST compile with _GLIBCXX_USE_CXX11_ABI=0 to match.
# Mismatch causes silent heap corruption when std::string crosses the ABI
# boundary (old ABI = COW 8 bytes, new ABI = SSO 32 bytes on x86_64).
#
# If you rebuild libwebrtc with CXX11 ABI enabled, change this to =1.
# Verify with: nm libwebrtc_full.a | grep -c __cxx11  (>0 means new ABI).

target_compile_definitions(NimbusStreamServer PRIVATE
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)

# -- Compile options -----------------------------------------------------------
# GCC/Clang warning suppressions (MSVC uses /W4 from the root CMakeLists).

if(NOT MSVC)
    target_compile_options(NimbusStreamServer PRIVATE
        -Wno-unused-parameter
        -Wno-missing-field-initializers
        -Wno-deprecated-declarations
        -Wno-deprecated-copy
        -Wno-unknown-pragmas
        -Wno-error
        -fPIC
    )
endif()

# -- Link libraries ------------------------------------------------------------
# AMD pattern: link against ssdk + platform libs.
# nsdk (our ssdk equivalent) already links libdatachannel, CUDA::cuda_driver,
# and the platform system libs (X11/evdev/ALSA on Linux; ws2_32/ole32/avrt/
# mmdevapi/winmm on Windows) via PUBLIC. We add libs the sample needs directly.

if(WIN32)
    # Windows: the SDK already links the Win32 system libs via nsdk PUBLIC.
    # The sample itself only needs dxgi (DXGI adapter enumeration in ServerAppWin)
    # and the Win32 input/audio libs that back the controller/WASAPI injectors.
    #   dxgi     — IDXGIFactory1 adapter enumeration (ServerAppWin::InitDXGI)
    #   ole32    — COM (WASAPI)
    #   avrt     — MMCSS thread priority (WASAPI capture thread)
    #   winmm    — multimedia timers
    #   ws2_32   — WinSock2
    #   user32   — SendInput / InjectTouchInput (controller injectors)
    # ViGEmClient (virtual gamepad) is linked transitively via nsdk PUBLIC
    # (sdk/CMakeLists.txt fetches it and defines NSDK_HAS_VIGEM).
    set(PLATFORM_LIBRARIES
        dxgi
        ole32
        avrt
        winmm
        ws2_32
        user32
    )
else()
    set(PLATFORM_LIBRARIES
        X11
        Xtst
        Xfixes
        Xrandr
        evdev
        asound
        # libdatachannel uses system OpenSSL for DTLS-SRTP.
        # The old BoringSSL conflict no longer applies since we replaced
        # Google's libwebrtc (which bundled BoringSSL) with libdatachannel.
        # SignalingServerFallback.cpp uses SHA1 for WebSocket handshake.
        crypto
        ssl
    )
endif()

# AMD pattern: add_dependencies ensures SDK builds before sample
add_dependencies(NimbusStreamServer nsdk)

# Link nsdk + session_mgr + mbedtls + platform libs
target_link_libraries(NimbusStreamServer PRIVATE
    nsdk
    session_mgr
    ${PLATFORM_LIBRARIES}
)

# mbedTLS (AMD pattern: separate link for encryption library)
if(TARGET mbedtls-custom)
    target_link_libraries(NimbusStreamServer PRIVATE mbedtls-custom)
else()
    target_link_libraries(NimbusStreamServer PRIVATE mbedtls mbedcrypto mbedx509)
endif()

# -- Install -------------------------------------------------------------------

install(TARGETS NimbusStreamServer
    RUNTIME DESTINATION bin
)

# -- NimbusSvc (Windows service launcher) ---------------------------------------
# Windows service that launches NimbusStreamServer.exe into the active console
# session as SYSTEM (1:1 clone of Sunshine's sunshinesvc.cpp). Handles session
# changes (WTS_CONSOLE_CONNECT), graceful Ctrl-C termination, and job objects
# for orphan cleanup. Standalone target — no SDK dependencies.
if(WIN32)
    add_executable(NimbusSvc NimbusSvc.cpp)
    target_link_libraries(NimbusSvc PRIVATE
        advapi32
        wtsapi32
        userenv
        kernel32
        user32
    )
    set_target_properties(NimbusSvc PROPERTIES OUTPUT_NAME "NimbusSvc")
    install(TARGETS NimbusSvc RUNTIME DESTINATION bin)
endif()

# -- nv_virtual_display helper (Windows only) ----------------------------------
# Standalone tool that forces a fake EDID onto the NVIDIA vGPU (VGX) output via
# NVAPI (NvAPI_GPU_SetEDID), creating an NVIDIA-driven composited display head on
# a headless cloud GPU VM (NVIDIA-native "fake monitor", OnePlay-style). It
# dynamic-loads nvapi64.dll at runtime, so it needs no extra link libraries and
# is fully isolated from the WebRTC/SDK headers.
if(WIN32)
    add_executable(nv_virtual_display nv_virtual_display.cpp)
    set_target_properties(nv_virtual_display PROPERTIES OUTPUT_NAME "nv_virtual_display")
    install(TARGETS nv_virtual_display RUNTIME DESTINATION bin)
endif()

# -- nv_display_ctl helper (Windows only) --------------------------------------
# Dynamic display-mode controller built against the OFFICIAL NvAPI SDK
# (third_party/nvapi). Applies ANY resolution/refresh on the VGX head via
# NvAPI_DISP_GetTiming (CVT-RB) + NvAPI_DISP_TryCustomDisplay/SaveCustomDisplay,
# then ChangeDisplaySettingsEx. Links the SDK x64 import lib (nvapi64.lib); the
# runtime nvapi64.dll ships with the NVIDIA driver on the VGX VM.
if(WIN32)
    set(NVAPI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/nvapi")
    add_executable(nv_display_ctl nv_display_ctl.cpp)
    target_include_directories(nv_display_ctl PRIVATE "${NVAPI_DIR}")
    target_link_libraries(nv_display_ctl PRIVATE "${NVAPI_DIR}/amd64/nvapi64.lib" user32)
    set_target_properties(nv_display_ctl PROPERTIES OUTPUT_NAME "nv_display_ctl")
    install(TARGETS nv_display_ctl RUNTIME DESTINATION bin)
endif()

# -- nimbus_drs helper (Windows only) ------------------------------------------
# Game seat driver profiles through the NvAPI Driver Settings (DRS) API: the
# stream frame rate on the Base Profile and per-title caps, low-latency mode
# and VSync from HKLM\SOFTWARE\Nimbuz\SeatDriver. NimbusSvc runs it as
# SYSTEM before each Cloud Gaming stream.
if(WIN32)
    add_executable(nimbus_drs nimbus_drs.cpp)
    target_include_directories(nimbus_drs PRIVATE "${NVAPI_DIR}")
    target_link_libraries(nimbus_drs PRIVATE "${NVAPI_DIR}/amd64/nvapi64.lib" user32 advapi32)
    set_target_properties(nimbus_drs PROPERTIES OUTPUT_NAME "nimbus_drs")
    install(TARGETS nimbus_drs RUNTIME DESTINATION bin)
endif()

# -- Company, product and version shown in the file properties -----------------
if(WIN32)
    function(nimbuz_version_info target description)
        set(NIMBUZ_FILE_DESCRIPTION "${description}")
        set(NIMBUZ_FILE_NAME "${target}.exe")
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/version.rc.in"
                       "${CMAKE_CURRENT_BINARY_DIR}/${target}.version.rc" @ONLY)
        target_sources(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/${target}.version.rc")
    endfunction()
    nimbuz_version_info(NimbusStreamServer "Nimbuz Stream Host")
    nimbuz_version_info(NimbusSvc "Nimbuz Stream Service")
    nimbuz_version_info(nv_virtual_display "Nimbuz Virtual Display Setup")
    nimbuz_version_info(nv_display_ctl "Nimbuz Display Control")
    nimbuz_version_info(nimbus_drs "Nimbuz Driver Profiles")
endif()
