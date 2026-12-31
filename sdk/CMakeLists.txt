# SPDX-License-Identifier: GPL-3.0-only
# Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
# Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
# Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
# This notice goes before any other licence note in this file.

# NimbusStream SDK — Core Library Build (GLOB approach)
# AMD ref: .amd-sdk-ref/sdk/CMakeLists.txt (ssdk)
#
# Builds ALL source files via GLOB_RECURSE into a single monolithic
# static library (nsdk). Platform-specific files are filtered out.
# This matches the VM's working build configuration.

cmake_minimum_required(VERSION 3.16)

# Build ALL source files
file(GLOB_RECURSE SOURCE_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
file(GLOB_RECURSE HEADER_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h")

# Filter out platform-specific files
if(UNIX)
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/win/.*")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*Win\\.cpp$")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*android/.*")
    # Apple (iOS/tvOS/macOS/visionOS) client capture is Objective-C++ (.mm),
    # built by the Xcode client project, not this server CMake. Exclude here.
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/apple/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*/win/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*Win\\.h$")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*android/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*/apple/.*")
elseif(WIN32)
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/lnx/.*")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/linux/.*")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*Linux\\.cpp$")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/xdg/.*")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*android/.*")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/apple/.*")
    # transport-nimbus is the Linux custom UDP/TCP transport (uses netinet/tcp.h, POSIX sockets).
    # On Windows we use transport-webrtc (libdatachannel). Exclude transport-nimbus entirely.
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/transport-nimbus/.*")
    # PulseAudio is Linux-only (server-side loopback capture). Windows uses WASAPI.
    # Opus + AAC encoders/decoders ARE built on Windows (opus + fdk-aac via vcpkg) —
    # WebRTC audio to browsers requires Opus, and the server InitAudioCodec uses OpusEncoder.
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/PulseAudioCapture\\.cpp$")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*/lnx/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*/linux/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*Linux\\.h$")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*/xdg/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*android/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*/apple/.*")
    list(FILTER HEADER_FILES EXCLUDE REGEX ".*/transport-nimbus/.*")
endif()

add_library(nsdk STATIC ${SOURCE_FILES} ${HEADER_FILES})

# NVIDIA Video Codec SDK 12.0 helper classes (NvEncoderCuda)
set(NVCODEC_SOURCES
    ${CMAKE_SOURCE_DIR}/third_party/NvCodecSDK/NvCodec/NvEncoder/NvEncoder.cpp
    ${CMAKE_SOURCE_DIR}/third_party/NvCodecSDK/NvCodec/NvEncoder/NvEncoderCuda.cpp
    ${CMAKE_SOURCE_DIR}/third_party/NvCodecSDK/NvCodec/NvDecoder/NvDecoder.cpp
)
target_sources(nsdk PRIVATE ${NVCODEC_SOURCES})
if(NOT MSVC)
    set_source_files_properties(${NVCODEC_SOURCES}
        PROPERTIES COMPILE_FLAGS "-Wno-catch-value -Wno-error"
    )
endif()
target_include_directories(nsdk PUBLIC
    ${CMAKE_SOURCE_DIR}/third_party/NvCodecSDK/Interface
    ${CMAKE_SOURCE_DIR}/third_party/NvCodecSDK/Utils
    ${CMAKE_SOURCE_DIR}/third_party/NvCodecSDK/NvCodec
)

# NvCodecUtils.h catch-by-value: not an issue with Clang (no -Wcatch-value warning).
# GCC builds would need: target_compile_options(nsdk PRIVATE -Wno-catch-value)

target_include_directories(nsdk PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/transports/transport-nimbus
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/mbedtls/include
)

if(NSDK_HAS_CUDA)
    target_include_directories(nsdk PUBLIC ${CUDAToolkit_INCLUDE_DIRS})
    target_compile_definitions(nsdk PUBLIC NSDK_HAS_CUDA=1)
    target_link_libraries(nsdk PUBLIC CUDA::cuda_driver)
endif()

# ── Sentry Native — enterprise crash + error telemetry ───────────────────
# Official docs: "Install the SDK by downloading the latest release."
# https://docs.sentry.io/platforms/native/
#
# The SDK is downloaded once to C:\nimbus-sdk\third_party\sentry-native by
# infrastructure/scripts/sentry-setup.ps1 (which runs Invoke-WebRequest on
# the Windows VM before the build). We then include it via add_subdirectory
# so there is NO internet access at CMake/MSBuild time, and no git submodule
# machinery (which caused googlesource.com HTTP 400 failures with FetchContent).
#
# Backend: inproc — in-process crash capture, no separate crashpad_handler.exe.
option(NSDK_USE_SENTRY "Build with Sentry Native crash/error telemetry" ON)
if(NSDK_USE_SENTRY)
    set(SENTRY_NATIVE_DIR "C:/nimbus-sdk/third_party/sentry-native"
        CACHE PATH "Path to pre-downloaded sentry-native source tree")

    if(NOT EXISTS "${SENTRY_NATIVE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR
            "sentry-native not found at ${SENTRY_NATIVE_DIR}.\n"
            "Run infrastructure/scripts/sentry-setup.ps1 on the Windows VM first.")
    endif()

    if(NOT DEFINED SENTRY_BACKEND)
        set(SENTRY_BACKEND "inproc" CACHE STRING "sentry-native backend" FORCE)
    endif()
    set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

    add_subdirectory("${SENTRY_NATIVE_DIR}" "${CMAKE_BINARY_DIR}/sentry-native-build" EXCLUDE_FROM_ALL)

    target_link_libraries(nsdk PUBLIC sentry::sentry)
    target_compile_definitions(nsdk PUBLIC NSDK_HAS_SENTRY=1)
    message(STATUS "  Telemetry: Sentry Native 0.14.2 (backend=${SENTRY_BACKEND}) from ${SENTRY_NATIVE_DIR}")
else()
    message(STATUS "  Telemetry: Sentry DISABLED (NSDK_USE_SENTRY=OFF) — Telemetry is a no-op")
endif()

# libevdev for uinput controllers (Linux)
if(UNIX AND NOT ANDROID)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(EVDEV libevdev)
        if(EVDEV_FOUND)
            target_include_directories(nsdk PUBLIC ${EVDEV_INCLUDE_DIRS})
            target_link_libraries(nsdk PUBLIC ${EVDEV_LIBRARIES})
        endif()
        pkg_check_modules(PULSE libpulse-simple)
        if(PULSE_FOUND)
            target_include_directories(nsdk PUBLIC ${PULSE_INCLUDE_DIRS})
            target_link_libraries(nsdk PUBLIC ${PULSE_LIBRARIES})
        endif()
        pkg_check_modules(OPUS opus)
        if(OPUS_FOUND)
            target_include_directories(nsdk PUBLIC ${OPUS_INCLUDE_DIRS})
            target_link_libraries(nsdk PUBLIC ${OPUS_LIBRARIES})
        endif()
    endif()
    target_link_libraries(nsdk PUBLIC pthread dl X11)

    # ── inputtino — enterprise virtual gamepad library ────────────────
    #
    # Used by Sunshine (NVIDIA GFN-compatible), Wolf, and Moonshine.
    # Creates virtual PS5 DualSense / Xbox / Switch controllers via /dev/uhid.
    # Full support: adaptive triggers, touchpad, LED, gyro, rumble.
    #
    # Reference: https://github.com/games-on-whales/inputtino
    # Blog: https://abeltra.me/blog/inputtino-uhid-1/
    #
    # NSDK_USE_INPUTTINO=ON enables inputtino (default OFF for backward compat)
    option(NSDK_USE_INPUTTINO "Use inputtino for enterprise gamepad (PS5/Xbox/Switch)" OFF)
    if(NSDK_USE_INPUTTINO)
        include(FetchContent)
        FetchContent_Declare(inputtino
            GIT_REPOSITORY https://github.com/games-on-whales/inputtino.git
            GIT_TAG        stable
        )
        FetchContent_MakeAvailable(inputtino)
        target_link_libraries(nsdk PUBLIC inputtino::libinputtino)
        target_compile_definitions(nsdk PUBLIC NSDK_USE_INPUTTINO=1)
        message(STATUS "  Gamepad: inputtino (PS5 DualSense/Xbox/Switch via UHID)")
    else()
        message(STATUS "  Gamepad: uinput (basic, no PS5 adaptive triggers)")
    endif()
elseif(WIN32)
    # Windows-native system libraries used by the SDK:
    #   ws2_32   — WinSock2 (net layer; also pragma-linked in Socket.h)
    #   ole32    — COM (WASAPI audio capture: CoCreateInstance/CoTaskMemFree)
    #   avrt     — MMCSS "Pro Audio" thread priority (WASAPILoopbackCapture)
    #   mmdevapi — Windows Core Audio device enumeration (WASAPI)
    #   winmm    — multimedia timers
    #   xinput   — XInput gamepad capture (controllers/client/win)
    #   user32   — SendInput / InjectTouchInput (server input injectors)
    #   cfgmgr32 — enable/disable dormant native HID slot devnodes
    #   d3d11    — Direct3D 11 device (NvFBCCaptureWin: duplication + CopyResource device)
    #   dxgi     — DXGI factory/adapter/output enumeration + DXGI Desktop Duplication
    #              (IDXGIOutput5::DuplicateOutput1 / IDXGIOutputDuplication::AcquireNextFrame).
    #              This is the Sunshine-1:1 Windows capture path (NvFBC is deprecated
    #              on Windows 10+, developer.nvidia.com/capture-sdk; Sunshine — the
    #              proven low-latency reference — uses DXGI Desktop Duplication, NOT
    #              Windows.Graphics.Capture). No WinRT/windowsapp dependency.
    # CUDA-D3D11 interop (cuGraphicsD3D11RegisterResource) is provided by
    # CUDA::cuda_driver, already linked PUBLIC above when NSDK_HAS_CUDA is set;
    # its <cudaD3D11.h> header ships with the CUDA Toolkit include dir.
    target_link_libraries(nsdk PUBLIC ws2_32 ole32 avrt mmdevapi winmm xinput user32 cfgmgr32 d3d11 dxgi hid)

    # ── Audio codecs: Opus + FDK-AAC (vcpkg) ──────────────────────────────
    #
    # AMD SDK 1:1 audio parity. WebRTC audio to browsers REQUIRES Opus
    # (OpusRtpPacketizer, RFC 7587, 48 kHz); the server InitAudioCodec creates
    # an OpusEncoder. AAC is supported for non-WebRTC clients (AMD parity).
    # Verified CMake targets (xiph/opus + mstorsjo/fdk-aac upstream CMakeLists):
    #   find_package(Opus CONFIG)    -> Opus::opus        (<opus/opus.h>)
    #   find_package(fdk-aac CONFIG) -> FDK-AAC::fdk-aac  (<fdk-aac/aacenc_lib.h>)
    find_package(Opus CONFIG REQUIRED)
    target_link_libraries(nsdk PUBLIC Opus::opus)
    target_compile_definitions(nsdk PUBLIC NSDK_HAS_OPUS=1)

    find_package(fdk-aac CONFIG REQUIRED)
    target_link_libraries(nsdk PUBLIC FDK-AAC::fdk-aac)
    target_compile_definitions(nsdk PUBLIC NSDK_HAS_AAC=1)
    message(STATUS "  Audio codecs: Opus (Opus::opus) + FDK-AAC (FDK-AAC::fdk-aac)")

    # ── ViGEmClient — virtual gamepad emulation (server WinGamepadInjector) ──
    #
    # ViGEmClient is the user-mode SDK for the ViGEmBus driver. It lets the
    # server create a virtual Xbox 360 / DualShock 4 controller that games see
    # as a real gamepad. We VENDOR the canonical nefarius/ViGEmClient source
    # 1:1 (pinned commit cb8c9f47870fcf661be22f38f354eb96e2123e88, the same
    # tree as release v1.16.107.0 per ViGEmClient.vcpkg CONTROL) under
    # third_party/ViGEmClient/ and build it as a static library directly — NO
    # network access at CMake/MSBuild time (FetchContent from a fork failed on
    # the air-gapped VM). The ViGEmBus kernel driver must be installed on the
    # host for vigem_connect to succeed at runtime.
    #
    # Build recipe mirrors the upstream CMakeLists.txt 1:1:
    #   SOURCES = src/ViGEmClient.cpp + src/Internal.h + src/resource.h
    #             + src/ViGEmClient.rc
    #   PUBLIC include dir = include/   (resolves <ViGEm/Client.h>,
    #             <ViGEm/Common.h>, <ViGEm/Util.h>, <ViGEm/km/BusShared.h>)
    #   PRIVATE include dir = src/      (ViGEmClient.cpp includes "Internal.h")
    #   system dep = setupapi (SetupDiGetClassDevs device enumeration).
    #
    # WinGamepadInjector.cpp is GUARDED on NSDK_HAS_VIGEM: when disabled the
    # injector compiles as a graceful no-op (mouse + keyboard + touch still
    # work). Mirrors the Linux inputtino optional-dependency pattern above.
    option(NSDK_USE_VIGEM "Use ViGEmClient for virtual gamepad injection (Windows)" ON)
    if(NSDK_USE_VIGEM)
        set(VIGEM_VENDOR_DIR "${CMAKE_SOURCE_DIR}/third_party/ViGEmClient")
        if(NOT EXISTS "${VIGEM_VENDOR_DIR}/src/ViGEmClient.cpp")
            message(FATAL_ERROR
                "Vendored ViGEmClient not found at ${VIGEM_VENDOR_DIR}/src/ViGEmClient.cpp")
        endif()
        add_library(ViGEmClient STATIC
            "${VIGEM_VENDOR_DIR}/src/ViGEmClient.cpp"
            "${VIGEM_VENDOR_DIR}/src/Internal.h"
            "${VIGEM_VENDOR_DIR}/src/resource.h"
            "${VIGEM_VENDOR_DIR}/src/ViGEmClient.rc"
        )
        target_include_directories(ViGEmClient
            PUBLIC  "${VIGEM_VENDOR_DIR}/include"
            PRIVATE "${VIGEM_VENDOR_DIR}/src"
        )
        target_link_libraries(ViGEmClient PUBLIC setupapi)
        if(NOT MSVC)
            target_compile_options(ViGEmClient PRIVATE -Wno-error)
        endif()

        target_link_libraries(nsdk PUBLIC ViGEmClient setupapi)
        target_compile_definitions(nsdk PUBLIC NSDK_HAS_VIGEM=1)
        message(STATUS "  Gamepad: ViGEmClient (vendored nefarius 1:1, virtual X360/DS4 via ViGEmBus)")
    else()
        message(STATUS "  Gamepad: DISABLED (NSDK_USE_VIGEM=OFF) — WinGamepadInjector is a no-op")
    endif()
endif()

if(NOT MSVC)
    target_compile_options(nsdk PRIVATE -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-value)
endif()

list(LENGTH SOURCE_FILES SRC_COUNT)
message(STATUS "  SDK sources:  ${SRC_COUNT} .cpp files")

# ── WebRTC Transport (GStreamer webrtcbin) ───────────────────────────────
# Enterprise WebRTC engine built on GStreamer `webrtcbin` (gst-plugins-bad),
# replacing libdatachannel. webrtcbin implements the W3C PeerConnection API:
# ICE/DTLS/SRTP, SDP offer/answer, RTP transport, and SCTP DataChannels.
#
# Required GStreamer dev modules (pkg-config names):
#   gstreamer-1.0        core (GstElement, GstPipeline, GstBus, GstPromise)
#   gstreamer-sdp-1.0    GstSDPMessage (parse/serialize SDP)
#   gstreamer-webrtc-1.0 webrtcbin + GstWebRTCSessionDescription / DataChannel
#   gstreamer-app-1.0    appsrc (gst_app_src_push_buffer) for NALU/PCM feed
#   glib-2.0 / gobject-2.0  GObject signals (create-offer, on-ice-candidate, …)
#
# Runtime plugins the pipeline instantiates (provided by the GStreamer install,
# NOT linked at compile time): webrtc, rtpmanager, rtp (rtph264pay/rtph265pay/
# rtpopuspay), videoparsersbad (h264parse/h265parse), opus (opusenc),
# audioconvert/audioresample, app, nice (libnice ICE), dtls, srtp, rsrtp
# (rtpgccbwe — Google Congestion Control, GStreamer 1.22+ official MSVC build).
#
# GStreamer root precedence:
#   1) -DGSTREAMER_ROOT=<path>            (explicit)
#   2) $ENV{GSTREAMER_1_0_ROOT_MSVC_X86_64} (official MSVC devel installer)
#   3) $ENV{GSTREAMER_ROOT}               (e.g. the unpacked 1.28.x tree)
#   4) pkg-config on PATH (Linux / MSYS2)

set(NSDK_GST_FOUND FALSE)

# -- 1/2/3: Windows MSVC -- discover via GStreamer root + its bundled pkgconfig --
if(WIN32)
    if(DEFINED GSTREAMER_ROOT AND EXISTS "${GSTREAMER_ROOT}")
        set(_GST_ROOT "${GSTREAMER_ROOT}")
    elseif(DEFINED ENV{GSTREAMER_1_0_ROOT_MSVC_X86_64})
        set(_GST_ROOT "$ENV{GSTREAMER_1_0_ROOT_MSVC_X86_64}")
    elseif(DEFINED ENV{GSTREAMER_ROOT})
        set(_GST_ROOT "$ENV{GSTREAMER_ROOT}")
    endif()

    if(DEFINED _GST_ROOT AND EXISTS "${_GST_ROOT}/include/gstreamer-1.0/gst/gst.h")
        message(STATUS "  WebRTC: GStreamer root = ${_GST_ROOT}")
        target_include_directories(nsdk PUBLIC
            "${_GST_ROOT}/include/gstreamer-1.0"
            "${_GST_ROOT}/include/glib-2.0"
            "${_GST_ROOT}/lib/glib-2.0/include"
            "${_GST_ROOT}/include"
        )
        target_link_directories(nsdk PUBLIC "${_GST_ROOT}/lib")
        target_link_libraries(nsdk PUBLIC
            gstreamer-1.0 gstsdp-1.0 gstwebrtc-1.0 gstapp-1.0 gstrtp-1.0
            gobject-2.0 glib-2.0 gio-2.0
        )
        target_compile_definitions(nsdk PUBLIC NSDK_HAS_WEBRTC=1)
        # gst-plugins-bad webrtc + codecparsers headers (webrtc_fwd.h, h264parse,
        # h265parse) are tagged "unstable API" and emit a #warning unless this is
        # defined. MSVC promotes #warning to error C1188 under /std:c++20 (only
        # /std:c++23preview accepts #warning), so we MUST define it. This is the
        # GStreamer-documented suppression (webrtc_fwd.h: "You can define
        # GST_USE_UNSTABLE_API to avoid this warning."). PUBLIC so sample TUs
        # that include the webrtc transport headers inherit it.
        target_compile_definitions(nsdk PUBLIC GST_USE_UNSTABLE_API)
        set(NSDK_GST_FOUND TRUE)
    endif()
endif()

# -- 4: pkg-config (Linux, MSYS2, or Windows with .pc files on PKG_CONFIG_PATH) --
if(NOT NSDK_GST_FOUND)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(GST
            gstreamer-1.0
            gstreamer-sdp-1.0
            gstreamer-webrtc-1.0
            gstreamer-app-1.0
            gstreamer-rtp-1.0
            gobject-2.0
            glib-2.0)
        if(GST_FOUND)
            message(STATUS "  WebRTC: GStreamer (pkg-config ${GST_gstreamer-1.0_VERSION})")
            target_include_directories(nsdk PUBLIC ${GST_INCLUDE_DIRS})
            target_link_libraries(nsdk PUBLIC ${GST_LIBRARIES})
            target_link_directories(nsdk PUBLIC ${GST_LIBRARY_DIRS})
            target_compile_options(nsdk PUBLIC ${GST_CFLAGS_OTHER})
            target_compile_definitions(nsdk PUBLIC NSDK_HAS_WEBRTC=1)
            # See note above: suppress gst-plugins-bad unstable-API #warning
            # (webrtc_fwd.h / h264parse / h265parse) which MSVC treats as error
            # C1188 under /std:c++20. GStreamer-documented define.
            target_compile_definitions(nsdk PUBLIC GST_USE_UNSTABLE_API)
            set(NSDK_GST_FOUND TRUE)
        endif()
    endif()
endif()

# ── Centralized signaling client (outbound WSS to the regional gateway) ──
#
# Default ON for production. The client needs a TLS WebSocket implementation and a JSON
# parser (jsoncpp + IXWebSocket) that are NOT vendored in this repository.
# Compiling it unconditionally — which the recursive GLOB above did — breaks a
# clean build on any machine without those headers installed, which is why it
# is excluded here rather than left to fail at compile time.
#
# Set -DNSDK_ENABLE_CENTRAL_SIGNALING=OFF only for an isolated local-development
# build; production workers dial the gateway outbound instead of listening for
# public inbound signaling.
option(NSDK_ENABLE_CENTRAL_SIGNALING
       "Build the outbound signaling-gateway client (requires jsoncpp + IXWebSocket)" ON)

set(NSDK_CENTRAL_SIGNALING_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/transports/transport-webrtc/CentralizedSignalingClient.cpp")

if(NOT NSDK_ENABLE_CENTRAL_SIGNALING)
    list(REMOVE_ITEM SOURCE_FILES ${NSDK_CENTRAL_SIGNALING_SRC})
    set_property(TARGET nsdk PROPERTY SOURCES ${SOURCE_FILES} ${HEADER_FILES} ${NVCODEC_SOURCES})
    message(STATUS "  Signaling: gateway client DISABLED (embedded server only)")
else()
    find_package(jsoncpp CONFIG REQUIRED)
    # IXWebSocket's exported vcpkg target references ZLIB::ZLIB; create the
    # imported target explicitly because older package configs omit the
    # find_dependency(ZLIB) call.
    find_package(ZLIB REQUIRED)
    find_package(ixwebsocket CONFIG REQUIRED)
    target_link_libraries(nsdk PUBLIC JsonCpp::JsonCpp ixwebsocket::ixwebsocket)
    target_compile_definitions(nsdk PUBLIC NSDK_HAS_CENTRAL_SIGNALING=1)
    message(STATUS "  Signaling: gateway client ENABLED")
endif()

if(NSDK_GST_FOUND)
    # webrtcbin transport files compile cleanly under the SDK warning flags.
    file(GLOB WEBRTC_TRANSPORT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/transports/transport-webrtc/*.cpp")
    if(NOT NSDK_ENABLE_CENTRAL_SIGNALING)
        list(REMOVE_ITEM WEBRTC_TRANSPORT_SOURCES ${NSDK_CENTRAL_SIGNALING_SRC})
    endif()
    if(NOT MSVC)
        set_source_files_properties(${WEBRTC_TRANSPORT_SOURCES}
            PROPERTIES COMPILE_FLAGS "-Wno-error -Wno-unused-parameter"
        )
    endif()
else()
    message(STATUS "  WebRTC: GStreamer NOT found -- WebRTC transport disabled")
    message(STATUS "    Install the GStreamer devel package (runtime + devel) or set")
    message(STATUS "    -DGSTREAMER_ROOT=<path> / GSTREAMER_1_0_ROOT_MSVC_X86_64.")
    # Exclude WebRTC transport files from the build
    file(GLOB WEBRTC_EXCLUDE CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/transports/transport-webrtc/*.cpp")
    list(REMOVE_ITEM SOURCE_FILES ${WEBRTC_EXCLUDE})
    set_property(TARGET nsdk PROPERTY SOURCES ${SOURCE_FILES} ${HEADER_FILES} ${NVCODEC_SOURCES})
endif()

# ── VSR NIM — NVIDIA Video Super Resolution AI upscaling (gRPC client) ────
#
# Offloads AI upscaling to an NVIDIA VSR NIM sidecar
# (nvcr.io/nim/nvidia/vsr-nim:1.0.10) over its documented bidirectional gRPC
# API (nvidia.video_processing.v1beta1.VideoSuperResolutionService.ProcessVideo).
#
# Default OFF: the SDK builds with ZERO new dependencies. VsrNimClient.cpp is
# always compiled (picked up by GLOB_RECURSE) but links as a logging no-op
# unless NSDK_ENABLE_VSR_NIM is defined.
#
# When ON we:
#   1) find gRPC++ + protobuf (CONFIG packages, e.g. from vcpkg: grpc, protobuf)
#   2) generate C++ + gRPC stubs from the .proto files under video/upscale/protos
#   3) compile them into an OBJECT lib and link it (plus gRPC++) into nsdk
#   4) define NSDK_ENABLE_VSR_NIM=1 so the real client body is compiled
#
# IMPORTANT: the bundled protos are reconstructed from NVIDIA's public API docs.
# For guaranteed wire compatibility, replace video/upscale/protos/**/*.proto with
# the authoritative proto from nim/nvidia/vsr-nim-compressed-video-quickstart:1.0.10
# (samples/protos/video_processing/) before enabling this in production.
#
# NOTE: this block is intentionally placed AFTER the WebRTC section, which may
# reset the nsdk SOURCES property when GStreamer is absent. target_sources /
# target_link_libraries below append, so they survive that reset.
option(NSDK_ENABLE_VSR_NIM "Build with NVIDIA VSR NIM gRPC AI-upscaling client" OFF)
if(NSDK_ENABLE_VSR_NIM)
    find_package(Protobuf CONFIG REQUIRED)
    find_package(gRPC CONFIG REQUIRED)

    set(_VSR_PROTO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/video/upscale/protos")
    set(_VSR_PROTO_FILES
        "${_VSR_PROTO_ROOT}/nvidia/video_processing/v1beta1/common.proto"
        "${_VSR_PROTO_ROOT}/nvidia/video_processing/v1beta1/vsr.proto")
    set(_VSR_GEN_DIR "${CMAKE_BINARY_DIR}/generated/vsr")
    file(MAKE_DIRECTORY "${_VSR_GEN_DIR}")

    # OBJECT lib holding the generated protobuf + gRPC C++ sources. Using
    # protobuf_generate (shipped with the protobuf CONFIG package) keeps the
    # package directory structure, so the generated headers land at
    # ${_VSR_GEN_DIR}/nvidia/video_processing/v1beta1/{vsr,common}.pb.h and
    # .grpc.pb.h — exactly the include paths VsrNimClient.cpp uses.
    add_library(vsr_proto OBJECT ${_VSR_PROTO_FILES})
    target_link_libraries(vsr_proto PUBLIC protobuf::libprotobuf gRPC::grpc++)
    target_include_directories(vsr_proto PUBLIC "$<BUILD_INTERFACE:${_VSR_GEN_DIR}>")

    protobuf_generate(
        TARGET vsr_proto
        IMPORT_DIRS "${_VSR_PROTO_ROOT}"
        PROTOC_OUT_DIR "${_VSR_GEN_DIR}")

    protobuf_generate(
        TARGET vsr_proto
        LANGUAGE grpc
        GENERATE_EXTENSIONS .grpc.pb.h .grpc.pb.cc
        PLUGIN "protoc-gen-grpc=$<TARGET_FILE:gRPC::grpc_cpp_plugin>"
        IMPORT_DIRS "${_VSR_PROTO_ROOT}"
        PROTOC_OUT_DIR "${_VSR_GEN_DIR}")

    target_link_libraries(nsdk PUBLIC vsr_proto gRPC::grpc++ protobuf::libprotobuf)
    target_include_directories(nsdk PUBLIC "${_VSR_GEN_DIR}")
    target_compile_definitions(nsdk PUBLIC NSDK_ENABLE_VSR_NIM=1)
    message(STATUS "  AI Upscaling: VSR NIM gRPC client ENABLED (nvidia.video_processing.v1beta1)")
else()
    message(STATUS "  AI Upscaling: VSR NIM DISABLED (NSDK_ENABLE_VSR_NIM=OFF) — VsrNimClient is a no-op")
endif()
