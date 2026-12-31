cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(NimbusDualSense LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

enable_testing()

add_library(nimbus_dualsense STATIC
    client/hid_parser/DualSenseParser.cpp
    client/hid_parser/DualSenseOutputParser.cpp
    client/controller_core/NimbusControllerCore.cpp
    client/dualsense_capture/DualSenseCapture.cpp
    protocol/NimbusControllerProtocol.cpp
)

if(WIN32)
    target_sources(nimbus_dualsense PRIVATE
        client/dualsense_capture/win/WinDualSenseCapture.cpp
    )
    target_link_libraries(nimbus_dualsense PUBLIC hid setupapi)
endif()

target_include_directories(nimbus_dualsense PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

add_executable(nimbus_dualsense_parser_tests
    tests/dualsense_parser_tests.cpp
)
target_link_libraries(nimbus_dualsense_parser_tests PRIVATE nimbus_dualsense)

add_executable(nimbus_controller_protocol_tests
    tests/protocol_tests.cpp
)
target_link_libraries(nimbus_controller_protocol_tests PRIVATE nimbus_dualsense)

add_executable(NimbusControllerDiagnostics
    tools/NimbusControllerDiagnostics.cpp
)
target_link_libraries(NimbusControllerDiagnostics PRIVATE nimbus_dualsense)

add_test(NAME nimbus_dualsense_parser_tests COMMAND nimbus_dualsense_parser_tests)
add_test(NAME nimbus_controller_protocol_tests COMMAND nimbus_controller_protocol_tests)

set_target_properties(
    nimbus_dualsense
    nimbus_dualsense_parser_tests
    nimbus_controller_protocol_tests
    NimbusControllerDiagnostics
    PROPERTIES FOLDER "nimbus-dualsense"
)
