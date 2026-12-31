# =============================================================================
# nimbus-eos — native in-VM Epic Online Services ownership verifier
# =============================================================================
# Builds `nimbus-eos-verify`, a small headless console tool that runs ON the
# Windows gaming VM (also builds on Linux/Mac for CI). It logs the user into
# Epic using their refresh token and calls the native EOS Ecom interface
# (EOS_Ecom_QueryOwnership + EOS_Ecom_QueryOwnershipToken) to verify the user
# owns a catalog item before the game is launched. The signed ownership token
# is printed so the api-gateway can cryptographically re-verify the verdict
# (RS512 + Epic JWK) rather than trusting the VM blindly.
#
# Configure with the EOS SDK location (the folder that contains SDK/Include,
# SDK/Bin, SDK/Lib). Defaults to the in-repo reference copy (.eos-sdk-ref):
#
#   cmake -S . -B build -DEOS_SDK_DIR=C:/path/to/EOS-SDK
#   cmake --build build --config Release
# =============================================================================
cmake_minimum_required(VERSION 3.16)
project(nimbus_eos LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ── Locate the EOS SDK ───────────────────────────────────────────────────────
if(NOT DEFINED EOS_SDK_DIR)
  if(DEFINED ENV{EOS_SDK_DIR})
    set(EOS_SDK_DIR "$ENV{EOS_SDK_DIR}")
  else()
    # Fall back to the reference SDK vendored at the repo root.
    set(EOS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.eos-sdk-ref")
  endif()
endif()
get_filename_component(EOS_SDK_DIR "${EOS_SDK_DIR}" ABSOLUTE)

set(EOS_INCLUDE_DIR "${EOS_SDK_DIR}/SDK/Include")
set(EOS_BIN_DIR "${EOS_SDK_DIR}/SDK/Bin")
set(EOS_LIB_DIR "${EOS_SDK_DIR}/SDK/Lib")

if(NOT EXISTS "${EOS_INCLUDE_DIR}/eos_sdk.h")
  message(FATAL_ERROR "EOS SDK headers not found at ${EOS_INCLUDE_DIR}. Set -DEOS_SDK_DIR=<path-to-EOS-SDK>.")
endif()

add_executable(nimbus-eos-verify src/main.cpp)
target_include_directories(nimbus-eos-verify PRIVATE "${EOS_INCLUDE_DIR}")

# ── Link the platform-specific EOS shared library ────────────────────────────
if(WIN32)
  target_link_libraries(nimbus-eos-verify PRIVATE "${EOS_LIB_DIR}/EOSSDK-Win64-Shipping.lib")
  add_custom_command(TARGET nimbus-eos-verify POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${EOS_BIN_DIR}/EOSSDK-Win64-Shipping.dll" "$<TARGET_FILE_DIR:nimbus-eos-verify>"
    COMMENT "Copying EOSSDK-Win64-Shipping.dll next to nimbus-eos-verify")
elseif(APPLE)
  target_link_libraries(nimbus-eos-verify PRIVATE "${EOS_BIN_DIR}/libEOSSDK-Mac-Shipping.dylib")
else() # Linux
  find_package(Threads REQUIRED)
  target_link_libraries(nimbus-eos-verify PRIVATE "${EOS_BIN_DIR}/libEOSSDK-Linux-Shipping.so" Threads::Threads ${CMAKE_DL_LIBS})
  set_target_properties(nimbus-eos-verify PROPERTIES
    BUILD_RPATH "${EOS_BIN_DIR}" INSTALL_RPATH "${EOS_BIN_DIR}")
endif()
