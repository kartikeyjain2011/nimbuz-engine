cmake_minimum_required(VERSION 3.15)

# Define the project name
project(NimbusStreamClient)

# On Windows we want the client to be a Windows (non-console) application
if(MSVC)
    set(CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG} /SUBSYSTEM:WINDOWS")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /SUBSYSTEM:WINDOWS")
endif()

# Define source files
set(SOURCE_FILES
    "main.cpp"
    "ClientApp.cpp"
)

# Define header files
set(HEADER_FILES
    "ClientApp.h"
    "ClientConfig.h"
)

# Add platform-specific files:
if(WIN32)
    set(SOURCE_FILES ${SOURCE_FILES}
        "ClientAppWin.cpp"
    )
    set(HEADER_FILES ${HEADER_FILES}
        "ClientAppWin.h"
    )
elseif(UNIX)
    set(SOURCE_FILES ${SOURCE_FILES}
        "ClientAppLinux.cpp"
    )
    set(HEADER_FILES ${HEADER_FILES}
        "ClientAppLinux.h"
    )
endif()

# Add the executable
add_executable(NimbusStreamClient ${SOURCE_FILES} ${HEADER_FILES})

# Include directories
target_include_directories(NimbusStreamClient PUBLIC
    ../../sdk
    ../../
)

# Compile definitions
target_compile_definitions(NimbusStreamClient PRIVATE
    $<$<CONFIG:Debug>:_DEBUG;_CONSOLE>
    $<$<CONFIG:Release>:NDEBUG;_CONSOLE>
)

# Link SDK libraries
set(LIBRARIES
    nsdk
)

if(WIN32)
    # Client Win32 system libs:
    #   ws2_32/iphlpapi — networking
    #   xinput          — WinGamepadCapture (XInputGetState/XInputSetState)
    #   user32          — WM_INPUT/WM_TOUCH/SendMessage (mouse/keyboard/touch capture)
    #   dxgi            — adapter enumeration for the DX11 presenter
    #   imm32           — ImmAssociateContext (IME disable in OnAppInit)
    set(PLATFORM_LIBRARIES ws2_32 iphlpapi xinput user32 dxgi imm32)
elseif(UNIX)
    # Core: X11, XInput2, Xcursor, Xfixes, pthreads
    # CUDA: NVIDIA CUDA driver API (for NVDEC decode)
    # PulseAudio: audio playback (pa_simple)
    # evdev: input device capture (keyboard, mouse, gamepad)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBPULSE REQUIRED libpulse-simple)
    pkg_check_modules(LIBEVDEV REQUIRED libevdev)

    set(PLATFORM_LIBRARIES
        pthread
        X11 Xi Xcursor Xfixes
        cuda
        nvcuvid
        fdk-aac
        ${LIBPULSE_LIBRARIES}
        ${LIBEVDEV_LIBRARIES}
    )

    # Add include directories from pkg-config
    target_include_directories(NimbusStreamClient PRIVATE
        ${LIBPULSE_INCLUDE_DIRS}
        ${LIBEVDEV_INCLUDE_DIRS}
    )
endif()

add_dependencies(NimbusStreamClient nsdk mbedtls-custom)

# Suppress -Werror for NvCodecUtils.h (third_party code catches std::bad_alloc by value)
if(NOT MSVC)
    target_compile_options(NimbusStreamClient PRIVATE -Wno-catch-value)
endif()

target_link_libraries(NimbusStreamClient PRIVATE
    ${LIBRARIES}
    ${PLATFORM_LIBRARIES}
)

# Additional link directories
target_link_directories(NimbusStreamClient PRIVATE
    $<$<CONFIG:Debug>:${CMAKE_SOURCE_DIR}/bin/Debug>
    $<$<CONFIG:Release>:${CMAKE_SOURCE_DIR}/bin/Release>
)

# Link mbedTLS library
target_link_libraries(NimbusStreamClient PRIVATE
    mbedtls-custom
)
