# NimbusStreamClient-Android native build configuration
#
# For more information about using CMake with Android Studio, read the
# documentation: https://d.android.com/studio/projects/add-native-code.html

cmake_minimum_required(VERSION 3.22.1)

project("NimbusStreamClient")

message(STATUS "Building ${CMAKE_PROJECT_NAME} for Android (${CMAKE_SYSTEM_PROCESSOR})")

set(NSDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(NSDK_BIN_PATH ${NSDK_DIR}/bin/${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}/${CMAKE_BUILD_TYPE})

# Pre-built SDK libraries
set(NSDK_LIBRARIES
    "${NSDK_BIN_PATH}/libnsdk.a"
    "${NSDK_BIN_PATH}/libnsdk_net.a"
    "${NSDK_BIN_PATH}/libnsdk_util.a"
    "${NSDK_BIN_PATH}/libmbedtls-custom.a"
)

# Source files
set(SOURCE_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/NimbusStreamJNI.cpp
)

# Build shared library for JNI
add_library(${PROJECT_NAME} SHARED ${SOURCE_FILES})

add_definitions(-DANDROID)

add_dependencies(${PROJECT_NAME} nsdk nsdk_net nsdk_util mbedtls-custom)

# Include directories
set(NSDK_INCLUDE_DIRS
    "${NSDK_DIR}/sdk"
    "${NSDK_DIR}"
)
target_include_directories(${PROJECT_NAME} PUBLIC ${NSDK_INCLUDE_DIRS})

# Link libraries
target_link_libraries(${PROJECT_NAME} PRIVATE
    android
    log
    aaudio
    jnigraphics
    GLESv2
    EGL
    ${NSDK_LIBRARIES}
)
