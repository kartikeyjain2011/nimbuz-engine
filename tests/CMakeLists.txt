cmake_minimum_required(VERSION 3.16)

project(NimbusControllerAttachmentTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

add_executable(controller_attachment_tests
    controller_attachment_tests.cpp
    ../sdk/controllers/server/ControllerAttachment.cpp
    # Platform-neutral and holds no device handle, so the report encoder is
    # testable without the driver package.
    ../sdk/controllers/server/NimbuzzGenericHid.cpp
    ../sdk/controllers/server/NimbuzzDualSenseHid.cpp
    ../sdk/controllers/server/NimbuzzNativeHid.cpp
)

target_include_directories(controller_attachment_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk"
)

add_test(NAME controller_attachment_tests COMMAND controller_attachment_tests)

add_executable(seat_state_tests seat_state_tests.cpp)
add_test(NAME seat_state_tests COMMAND seat_state_tests)

add_executable(bitrate_policy_tests
    bitrate_policy_tests.cpp
    ../sdk/video/ABREngine.cpp
    ../sdk/util/QoS/QoS.cpp
)
target_include_directories(bitrate_policy_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk"
)
add_test(NAME bitrate_policy_tests COMMAND bitrate_policy_tests)

add_executable(stream_mode_policy_tests stream_mode_policy_tests.cpp)
add_test(NAME stream_mode_policy_tests COMMAND stream_mode_policy_tests)

add_executable(frame_budget_tests frame_budget_tests.cpp)
add_test(NAME frame_budget_tests COMMAND frame_budget_tests)

add_executable(web_app_protocol_tests web_app_protocol_tests.cpp)
add_test(NAME web_app_protocol_tests COMMAND web_app_protocol_tests)

add_executable(game_watch_tests game_watch_tests.cpp)
add_test(NAME game_watch_tests COMMAND game_watch_tests)

add_executable(bandwidth_recovery_tests bandwidth_recovery_tests.cpp)
add_test(NAME bandwidth_recovery_tests COMMAND bandwidth_recovery_tests)

add_executable(enterprise_rate_control_tests enterprise_rate_control_tests.cpp)
add_test(NAME enterprise_rate_control_tests COMMAND enterprise_rate_control_tests)

if(WIN32)
    add_executable(native_hid_slot_integration
        win_native_hid_integration.cpp
        ../sdk/controllers/server/NimbuzzGenericHid.cpp
        ../sdk/controllers/server/NimbuzzDualSenseHid.cpp
        ../sdk/controllers/server/NimbuzzNativeHid.cpp
        ../sdk/controllers/server/win/WinNativeHidSink.cpp
    )

    target_include_directories(native_hid_slot_integration PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../sdk"
    )

    target_link_libraries(native_hid_slot_integration PRIVATE
        setupapi
        hid
        cfgmgr32
        advapi32
    )

    add_test(NAME native_hid_slot_integration COMMAND native_hid_slot_integration)
endif()
