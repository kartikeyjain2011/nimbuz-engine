# NimbusStream SDK — Controllers Module
# AMD ref: .amd-sdk-ref/sdk/controllers/CMakeLists.txt
#
# Input handling: keyboard, mouse, gamepad, touch, cursor management.
# All sources propagated to parent via PARENT_SCOPE (AMD monolithic pattern).

set(SOURCE_FILES_CTRLS
    ${SOURCE_FILES}
    ${CMAKE_CURRENT_SOURCE_DIR}/TouchEvent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/InputSerializer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/InputDeserializer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/CursorManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/client/ControllerBase.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/client/ControllerManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/client/MouseController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/client/KeyboardController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/client/GameController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/client/MouseCursor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/client/TouchEvent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/server/ControllerManagerSvr.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/server/MouseControllerSvr.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/server/KeyboardControllerSvr.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/server/GameControllerSvr.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/server/TouchScreenControllerSvr.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/ScancodeTable.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/VirtualKeyTable.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/GamepadMappingTable.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/KeyLayoutTable.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/MouseButtonTable.cpp
)

set(HEADER_FILES_CTRLS
    ${HEADER_FILES}
    ${CMAKE_CURRENT_SOURCE_DIR}/ControllerTypes.h
    ${CMAKE_CURRENT_SOURCE_DIR}/UserInput.h
    ${CMAKE_CURRENT_SOURCE_DIR}/TouchEvent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/InputSerializer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/InputDeserializer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/CursorManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/client/ControllerBase.h
    ${CMAKE_CURRENT_SOURCE_DIR}/client/ControllerManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/client/MouseController.h
    ${CMAKE_CURRENT_SOURCE_DIR}/client/KeyboardController.h
    ${CMAKE_CURRENT_SOURCE_DIR}/client/GameController.h
    ${CMAKE_CURRENT_SOURCE_DIR}/client/MouseCursor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/client/TouchEvent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/server/ControllerBaseSvr.h
    ${CMAKE_CURRENT_SOURCE_DIR}/server/ControllerManagerSvr.h
    ${CMAKE_CURRENT_SOURCE_DIR}/server/MouseControllerSvr.h
    ${CMAKE_CURRENT_SOURCE_DIR}/server/KeyboardControllerSvr.h
    ${CMAKE_CURRENT_SOURCE_DIR}/server/GameControllerSvr.h
    ${CMAKE_CURRENT_SOURCE_DIR}/server/TouchScreenControllerSvr.h
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/ScancodeTable.h
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/VirtualKeyTable.h
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/GamepadMappingTable.h
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/KeyLayoutTable.h
    ${CMAKE_CURRENT_SOURCE_DIR}/tbls/MouseButtonTable.h
)

# Platform-specific sources
if(WIN32)
    set(SOURCE_FILES ${SOURCE_FILES_CTRLS}
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinMouseCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinKeyboardCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinGamepadCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinTouchCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinInputManager.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinMouseInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinKeyboardInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinGamepadInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinTouchInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinInputInjector.cpp
        PARENT_SCOPE
    )
    set(HEADER_FILES ${HEADER_FILES_CTRLS}
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinMouseCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinKeyboardCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinGamepadCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinTouchCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/win/WinInputManager.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinMouseInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinKeyboardInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinGamepadInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinTouchInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/win/WinInputInjector.h
        PARENT_SCOPE
    )
elseif(ANDROID)
    set(SOURCE_FILES ${SOURCE_FILES_CTRLS}
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidTouchCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidGamepadCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidKeyboardCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidSensorCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidInputManager.cpp
        PARENT_SCOPE
    )
    set(HEADER_FILES ${HEADER_FILES_CTRLS}
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidTouchCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidGamepadCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidKeyboardCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidSensorCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/android/AndroidInputManager.h
        PARENT_SCOPE
    )
elseif(UNIX)
    set(SOURCE_FILES ${SOURCE_FILES_CTRLS}
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevMouseCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevKeyboardCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevGamepadCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevTouchCapture.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/LinuxInputManager.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputMouseInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputKeyboardInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputGamepadInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputTouchInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/LinuxInputInjector.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/DBusConnection.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/XdgDesktopPortal.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/XdgRemoteDesktop.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/XdgScreenCast.cpp
        PARENT_SCOPE
    )
    set(HEADER_FILES ${HEADER_FILES_CTRLS}
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevMouseCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevKeyboardCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevGamepadCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/EvdevTouchCapture.h
        ${CMAKE_CURRENT_SOURCE_DIR}/client/lnx/LinuxInputManager.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputMouseInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputKeyboardInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputGamepadInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/UinputTouchInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/server/lnx/LinuxInputInjector.h
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/DBusConnection.h
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/XdgDesktopPortal.h
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/XdgRemoteDesktop.h
        ${CMAKE_CURRENT_SOURCE_DIR}/xdg/XdgScreenCast.h
        PARENT_SCOPE
    )
endif()
