cmake_minimum_required(VERSION 3.15)
project(mbedtls-custom LANGUAGES C)

# ─────────────────────────────────────────────────────────────────────────────
# NimbusStream SDK — Mbed TLS Custom Build
#
# Minimal static library from Mbed TLS 3.x for AES-256-GCM encryption.
# Only includes modules required by NCipher (AES-GCM, PBKDF2, SHA-256, CSPRNG).
#
# Source: https://github.com/Mbed-TLS/mbedtls (tag: mbedtls-3.6.3 or later)
# Framework: https://github.com/Mbed-TLS/mbedtls-framework
#
# Usage in parent CMakeLists.txt:
#   add_subdirectory(mbedtls-custom)
#   target_link_libraries(nimbus-stream-sdk PRIVATE mbedtls-custom)
# ─────────────────────────────────────────────────────────────────────────────

set(MBEDTLS_ROOT "${CMAKE_SOURCE_DIR}/mbedtls" CACHE PATH "Path to mbedtls source tree")

if(NOT EXISTS "${MBEDTLS_ROOT}/include/mbedtls/gcm.h")
    message(FATAL_ERROR
        "Mbed TLS source not found at ${MBEDTLS_ROOT}.\n"
        "Clone it: git submodule add https://github.com/Mbed-TLS/mbedtls.git mbedtls\n"
        "Or set -DMBEDTLS_ROOT=/path/to/mbedtls")
endif()

# ── Source files — build ALL mbedtls library sources ──────────────────────────
# In mbedtls 3.6.x, internal dependencies between modules are complex
# (md.c dispatches to all hash impls, pkcs5.c needs ASN.1 + OID, etc.).
# Rather than cherry-picking and chasing transitive deps, we build everything.
# The linker strips unused symbols. Total: ~108 .c files, compiles in seconds.
file(GLOB MBEDTLS_SOURCES "${MBEDTLS_ROOT}/library/*.c")
set(MBEDTLS_SOURCES_FILTERED ${MBEDTLS_SOURCES})

# ── Static library ────────────────────────────────────────────────────────────
add_library(mbedtls-custom STATIC ${MBEDTLS_SOURCES_FILTERED})

target_include_directories(mbedtls-custom PUBLIC
    ${MBEDTLS_ROOT}/include
)

# Suppress warnings in third-party code
if(MSVC)
    target_compile_options(mbedtls-custom PRIVATE /W0)
else()
    target_compile_options(mbedtls-custom PRIVATE -w)
endif()

# Output directories
set_target_properties(mbedtls-custom PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    POSITION_INDEPENDENT_CODE ON
)
