# Nimbus DualSense Driver

Version **0.1** — Phase 1: physical DualSense capture, HID parse, and
normalized `NimbusControllerState`.

This is a controller virtualization platform, not an XInput wrapper. Phase 1
proves the physical report path before any virtual HID or kernel component
is written.

```text
Physical DualSense
       │
       ▼
HID capture (USB / Bluetooth)
       │
       ▼
DualSense parser
       │
       ▼
NimbusControllerState
       │
       ▼
NimbusControllerDiagnostics.exe
```

Later phases add the Nimbus protocol, cloud agent, and a Nimbus-owned virtual
HID device. The virtual device identity is **not** Sony's VID/PID.

## Build

See [BUILD.md](BUILD.md). Quick start from this directory:

```text
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## Docs

| Document | Contents |
|---|---|
| [documentation/ARCHITECTURE.md](documentation/ARCHITECTURE.md) | Layers, phases, latency, failure machine |
| [documentation/HID.md](documentation/HID.md) | Physical USB/BT report map; future virtual identity |
| [documentation/PROTOCOL.md](documentation/PROTOCOL.md) | Nimbus Controller Protocol v1 |
| [documentation/SECURITY.md](documentation/SECURITY.md) | Threat model |
| [documentation/TESTING.md](documentation/TESTING.md) | Test plan |
| [documentation/DRIVER.md](documentation/DRIVER.md) | Phase 3 virtual HID plan (not implemented yet) |
