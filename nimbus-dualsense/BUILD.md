# Build

## Standalone (recommended for Phase 1)

```text
cmake -S backend/nimbus-stream-cpp/nimbus-dualsense -B build-dualsense
cmake --build build-dualsense
ctest --test-dir build-dualsense --output-on-failure
```

Visual Studio 2022 (`-G "Visual Studio 17 2022" -A x64`) is the production
generator. On machines without MSVC, MinGW Makefiles also build the Phase 1
library, tests, and diagnostics.

Targets:

- `nimbus_dualsense` — static library
- `nimbus_dualsense_parser_tests`
- `nimbus_controller_protocol_tests`
- `NimbusControllerDiagnostics`

Windows links `hid.lib` and `setupapi.lib` for live capture. Parser and
protocol tests are platform-neutral.

## From the NimbusStream SDK tree

The root `backend/nimbus-stream-cpp/CMakeLists.txt` adds this directory as a
subdirectory. It is not part of the `nsdk` GLOB.

## Diagnostics

```text
NimbusControllerDiagnostics --list
NimbusControllerDiagnostics --live 0
NimbusControllerDiagnostics --live 0 --frames 3
NimbusControllerDiagnostics --parse-hex report.hex
```

`--parse-hex` works without a physical controller. `--frames N` exits after
N successful reports so live capture can be scripted. Prefer USB for live
proof; Windows Bluetooth HID interrupt reads are often silent.
