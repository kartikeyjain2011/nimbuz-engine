# Nimbus Controller Protocol v1

High-frequency controller state is binary. JSON is not used on this path.

## Frame

Little-endian. Fixed header, then a typed payload.

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | Magic `0x43 0x4E` (`NC`) |
| 2 | 1 | `protocolVersion` = 1 |
| 3 | 1 | `packetType` |
| 4 | 4 | `deviceId` (session-local, not a VID/PID or serial) |
| 8 | 4 | `sequence` (starts at 1, no wrap accepted) |
| 12 | 8 | `timestampUs` (sender monotonic) |
| 20 | 2 | `payloadBytes` |
| 22 | N | payload |

Packet types: `1` input, `2` output, `3` disconnect, `4` keepalive.

## Input payload (48 bytes)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | Button bitmask |
| 4 | 1 | LX |
| 5 | 1 | LY |
| 6 | 1 | RX |
| 7 | 1 | RY |
| 8 | 1 | L2 |
| 9 | 1 | R2 |
| 10 | 1 | Connected (`1`/`0`) |
| 11 | 1 | Battery percent 0…100 |
| 12 | 1 | Charging (`0` none, `1` charging, `2` full) |
| 13 | 1 | Reserved |
| 14 | 8 | Touch 0: active, id, x LE16, y LE16, pad |
| 22 | 8 | Touch 1 |
| 30 | 12 | Gyro/accel int16 LE |
| 42 | 6 | Reserved |

Button bits: 0 Cross, 1 Circle, 2 Square, 3 Triangle, 4 L1, 5 R1, 6 L3,
7 R3, 8 Create, 9 Options, 10 PS, 11 Touchpad, 12 Mute, 13 Up, 14 Down,
15 Left, 16 Right.

The wire never carries Gamepad.id, VID/PID, serial, Bluetooth address, or
a raw HID path.

## Receiver rules

1. Reject bad magic, version, length, or `sequence == 0`.
2. Duplicate `sequence` → drop.
3. `sequence < last` → stale / out-of-order, drop.
4. `sequence > last + 1` → gap warning, **accept** (latest state wins).
5. Sender timestamp moving backwards by more than 250 ms → drop.
6. No accepted input for 250 ms → neutralize and mark disconnected.

## Authentication

Phase 1 validates structure only. Cloud transport must bind packets to the
existing WebRTC session (already authenticated). The kernel, when it exists,
must treat every user buffer as untrusted.
