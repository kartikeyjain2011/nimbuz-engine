cmake_minimum_required(VERSION 3.15)

# ─────────────────────────────────────────────────────────────────────────────
# NimbusStream SDK — Video Module Build Configuration
#
# AMD reference: sdk/video/CMakeLists.txt
# Replaces AMD's AMF VCN encoders/UVD decoders with NVIDIA NVENC/NVDEC.
# Adds NvFBC capture and FrameRateController (not present in AMD SDK).
#
# Structure:
#   sdk/video/              — pipeline core, defines, capture, frame rate
#   sdk/video/encoders/     — NVENC H.264/HEVC/AV1 + HDR + engine
#   sdk/video/decoders/     — NVDEC H.264/HEVC/AV1 + base + engine
#   sdk/video/android/      — Android MediaCodec encoder/decoder + receiver
#
# Dependencies:
#   - NVIDIA Video Codec SDK (nvEncodeAPI.h, cuviddec.h, nvcuvid.h)
#   - NVIDIA Capture SDK (NvFBC.h)
#   - CUDA Driver API (cuda.h)
#   - transport-common (NSize, NRect, npts, NBufferPtr, etc.)
# ─────────────────────────────────────────────────────────────────────────────

project(video)

# ── Platform-specific sources ─────────────────────────────────────────────────

if(ANDROID)
    set(ANDROID_SOURCE_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/android/MonoscopicVideoInputAndroid.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/android/VideoReceiverAndroid.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/android/MediaCodecEncoder.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/android/MediaCodecDecoder.cpp
    )
    set(ANDROID_HEADER_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/android/MonoscopicVideoInputAndroid.h
        ${CMAKE_CURRENT_SOURCE_DIR}/android/VideoReceiverAndroid.h
        ${CMAKE_CURRENT_SOURCE_DIR}/android/MediaCodecEncoder.h
        ${CMAKE_CURRENT_SOURCE_DIR}/android/MediaCodecDecoder.h
    )
else()
    set(PC_SOURCE_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/VideoReceiverPipelinePC.cpp
    )
    set(PC_HEADER_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/VideoReceiverPipelinePC.h
    )
endif()

# ── Source files ──────────────────────────────────────────────────────────────

set(SOURCE_FILES
    ${SOURCE_FILES}
    ${ANDROID_SOURCE_FILES}
    ${PC_SOURCE_FILES}

    # Shared definitions
    ${CMAKE_CURRENT_SOURCE_DIR}/Defines.cpp

    # Encoders (NVENC — replaces AMD GPUEncoder*)
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/VideoEncodeEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/HDREncoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/NvencH264Encoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/NvencHEVCEncoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/NvencAV1Encoder.cpp

    # Decoders (NVDEC — uses NVIDIA NvDecoder SDK 12.0 helper)
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/VideoDecodeEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecDecoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecH264Decoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecHEVCDecoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecAV1Decoder.cpp

    # NVIDIA Video Codec SDK 12.0 — NvDecoder helper (official NVIDIA code)
    ${CMAKE_SOURCE_DIR}/third_party/NvCodecSDK/NvCodec/NvDecoder/NvDecoder.cpp

    # NvCodecSDK logger global (required by NvDecoder.cpp -> ck() -> LOG())
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvCodecLogger.cpp

    # Capture (NvFBC — new, AMD uses Desktop Duplication)
    ${CMAKE_CURRENT_SOURCE_DIR}/NvFBCCapture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/NvFBCCursorCapture.cpp

    # Frame rate control (new — AMD inlines this)
    ${CMAKE_CURRENT_SOURCE_DIR}/FrameRateController.cpp

    # Pipeline core
    ${CMAKE_CURRENT_SOURCE_DIR}/MonoscopicVideoOutput.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/MonoscopicVideoInput.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/VideoReceiverPipeline.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/VideoDispatcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/VideoTransmitterAdapter.cpp
    PARENT_SCOPE
)

# ── Header files ──────────────────────────────────────────────────────────────

set(HEADER_FILES
    ${HEADER_FILES}
    ${ANDROID_HEADER_FILES}
    ${PC_HEADER_FILES}

    # Shared definitions
    ${CMAKE_CURRENT_SOURCE_DIR}/Defines.h

    # Encoders
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/VideoEncodeEngine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/HDREncoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/NvencH264Encoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/NvencHEVCEncoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/NvencAV1Encoder.h

    # Decoders
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/VideoDecodeEngine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecDecoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecH264Decoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecHEVCDecoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/NvdecAV1Decoder.h

    # Capture
    ${CMAKE_CURRENT_SOURCE_DIR}/NvFBCCapture.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NvFBCCursorCapture.h

    # Frame rate control
    ${CMAKE_CURRENT_SOURCE_DIR}/FrameRateController.h

    # Pipeline core
    ${CMAKE_CURRENT_SOURCE_DIR}/MonoscopicVideoOutput.h
    ${CMAKE_CURRENT_SOURCE_DIR}/MonoscopicVideoInput.h
    ${CMAKE_CURRENT_SOURCE_DIR}/VideoReceiverPipeline.h
    ${CMAKE_CURRENT_SOURCE_DIR}/VideoDispatcher.h
    ${CMAKE_CURRENT_SOURCE_DIR}/VideoTransmitterAdapter.h
    PARENT_SCOPE
)
