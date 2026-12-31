# NimbusStream SDK — Utilities Module
# AMD ref: .amd-sdk-ref/sdk/util/CMakeLists.txt
#
# Pipeline slot model, AV sync, QoS, encryption, stats, JNI bridge.
# All sources propagated to parent via PARENT_SCOPE (AMD monolithic pattern).

if(ANDROID)
    set(ANDROID_HEADER_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/JNIBridge.h
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/JNICallbackDispatcher.h
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/ANativeWindowHolder.h
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/AInputEventHolder.h
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/JavaObjectHolder.h
    )
    set(ANDROID_SOURCE_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/JNIBridge.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/JNICallbackDispatcher.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/ANativeWindowHolder.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/AInputEventHolder.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/jni/JavaObjectHolder.cpp
    )
else()
    set(ANDROID_HEADER_FILES)
    set(ANDROID_SOURCE_FILES)
endif()

# Define source files
set(SOURCE_FILES
    ${SOURCE_FILES}
    ${ANDROID_SOURCE_FILES}
    # Pipeline
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/PipelineSlot.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/PipelineManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/SynchronousSlot.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AsynchronousSlot.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AVDispatcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AVTransmitterAdapter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/TimestampCalibrator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AVSynchronizer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/FramePool.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/Timestamp.cpp
    # QoS
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/QoSController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/PanicMode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/JitterBuffer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/BandwidthEstimator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/LatencyTracker.cpp
    # Encryption
    ${CMAKE_CURRENT_SOURCE_DIR}/encryption/NCipher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encryption/AESEncryptor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/encryption/KeyExchange.cpp
    # Stats
    ${CMAKE_CURRENT_SOURCE_DIR}/stats/ComponentStats.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/stats/ClientStats.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/stats/StatsReporter.cpp
    PARENT_SCOPE
)

# Define header files
set(HEADER_FILES
    ${HEADER_FILES}
    ${ANDROID_HEADER_FILES}
    # Pipeline
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/PipelineSlot.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/PipelineManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/SynchronousSlot.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AsynchronousSlot.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AVDispatcher.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AVTransmitterAdapter.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/TimestampCalibrator.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/AVSynchronizer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/FramePool.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline/Timestamp.h
    # QoS
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/QoSController.h
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/PanicMode.h
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/JitterBuffer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/BandwidthEstimator.h
    ${CMAKE_CURRENT_SOURCE_DIR}/QoS/LatencyTracker.h
    # Encryption
    ${CMAKE_CURRENT_SOURCE_DIR}/encryption/NCipher.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encryption/AESEncryptor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/encryption/KeyExchange.h
    # Stats
    ${CMAKE_CURRENT_SOURCE_DIR}/stats/ComponentStats.h
    ${CMAKE_CURRENT_SOURCE_DIR}/stats/ClientStats.h
    ${CMAKE_CURRENT_SOURCE_DIR}/stats/StatsReporter.h
    PARENT_SCOPE
)
