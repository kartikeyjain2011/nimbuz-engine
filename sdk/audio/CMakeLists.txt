# NimbusStream SDK — Audio Module Build Configuration
# AMD ref: sdk/audio/CMakeLists.txt (ssdk audio module)
#
# Builds the audio subsystem: codecs, encoders, decoders, pipelines.
# Dependencies: libopus, fdk-aac
# Optional: AAudio (Android only)
#
# MIT License — Copyright (c) 2025 NimbusPlay

if (ANDROID)
    set(ANDROID_HEADER_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/android/AAudioPresenter.h
    )
    set(ANDROID_SOURCE_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/android/AAudioPresenter.cpp
    )
else()
    set(ANDROID_HEADER_FILES)
    set(ANDROID_SOURCE_FILES)
endif()

# Define source files
set(SOURCE_FILES
    ${SOURCE_FILES}
    ${ANDROID_SOURCE_FILES}
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/AudioEncodeEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/OpusEncoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/AACEncoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/PCMEncoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioOutput.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/AudioDecodeEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/OpusDecoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/AACDecoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/PCMDecoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioCodecs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioInput.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioReceiverPipeline.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioDispatcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioTransmitterAdapter.cpp
    PARENT_SCOPE
)

# Define header files
set(HEADER_FILES
    ${HEADER_FILES}
    ${ANDROID_HEADER_FILES}
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/AudioEncodeEngine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/OpusEncoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/AACEncoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encoders/PCMEncoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioOutput.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/AudioDecodeEngine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/OpusDecoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/AACDecoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/decoders/PCMDecoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioCodecs.h
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioInput.h
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioReceiverPipeline.h
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioDispatcher.h
    ${CMAKE_CURRENT_SOURCE_DIR}/AudioTransmitterAdapter.h
    PARENT_SCOPE
)
