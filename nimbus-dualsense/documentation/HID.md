# HID report specification

Physical DualSense reports are documented here so the parser can be tested
without copying vendor driver source. Layout matches the public USB HID
map used by the in-tree Linux `hid-playstation` driver (Sony copyright,
GPL-2.0-or-later — **do not copy that file**).

## Physical device detection

| Field | Value |
|---|---|
| Vendor | `0x054C` (Sony Interactive Entertainment) |
| DualSense product | `0x0CE6` |
| DualSense Edge product | `0x0DF2` |

These IDs identify a **physical** controller. They are not used as the
virtual device identity.

## USB input report `0x01` — 64 bytes

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Report ID `0x01` |
| 1 | 1 | Left stick X, 0 left … 255 right, center `0x80` |
| 2 | 1 | Left stick Y, 0 up … 255 down, center `0x80` |
| 3 | 1 | Right stick X |
| 4 | 1 | Right stick Y |
| 5 | 1 | L2 analog 0…255 |
| 6 | 1 | R2 analog 0…255 |
| 7 | 1 | Sequence |
| 8 | 1 | Buttons0: hat 0…3, Square 4, Cross 5, Circle 6, Triangle 7 |
| 9 | 1 | Buttons1: L1, R1, L2, R2, Create, Options, L3, R3 |
| 10 | 1 | Buttons2: PS, Touchpad click, Mute |
| 11 | 1 | Buttons3 / reserved |
| 12 | 4 | Reserved |
| 16 | 6 | Gyro X/Y/Z, int16 little-endian, raw |
| 22 | 6 | Accel X/Y/Z, int16 little-endian, raw |
| 28 | 4 | Sensor timestamp, uint32 LE (0.33 µs units) |
| 32 | 1 | Reserved |
| 33 | 4 | Touch 0: contact, x_lo, x_hi:4\|y_lo:4, y_hi |
| 37 | 4 | Touch 1 |
| 41 | 12 | Reserved |
| 53 | 3 | Status (battery in status[0]) |
| 56 | 8 | Reserved |

Hat nibble: 0 N, 1 NE, 2 E, 3 SE, 4 S, 5 SW, 6 W, 7 NW, 8 null.

Touch contact: bit 7 set = inactive; bits 6…0 = finger id.  
X = `(x_hi << 8) | x_lo`, Y = `(y_hi << 4) | y_lo`.

Battery in `status[0]`: capacity bits 3…0 (0…10, each step 10%), charging
bits 7…4 (`0` discharging, `1` charging, `2` full).

## Bluetooth input report `0x31` — 78 bytes

Byte 0 = `0x31`. Common 63-byte body starts at offset 2 (same fields as USB
offsets 1…63). Last 4 bytes are CRC-32 (IEEE), computed over seed `0xA1`
then the first 74 bytes, then inverted.

A short Bluetooth report `0x01` is rejected as unsupported in Phase 1.

Windows Bluetooth HID interrupt reads are unreliable compared with USB.
`WriteDualSenseBtEnableReport` builds a 78-byte output `0x31` with CRC-32
seed `0xA2` (same algorithm as input, different seed) for a later output
phase. Phase 1 does not write that packet on open — an experimental write
can drop the Bluetooth HID collection. Prefer USB when proving live capture.

## USB output report `0x02` — 63 bytes (decode only in Phase 1)

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Report ID `0x02` |
| 1 | 1 | valid_flag0 (bit 0 compatible vibration) |
| 2 | 1 | valid_flag1 (bit 2 lightbar) |
| 3 | 1 | Right motor |
| 4 | 1 | Left motor |
| 39 | 1 | valid_flag2 |
| 45 | 3 | Lightbar R/G/B |

Adaptive-trigger encoding is not decoded in Phase 1. The 27-byte common
reserved region is forwarded later as opaque effect data so input never
depends on trigger-effect layout guesses.

## Feature reports (physical, not synthesized in Phase 1)

| ID | Size | Purpose |
|---|---|---|
| `0x05` | 41 | Calibration |
| `0x09` | 20 | Pairing info |
| `0x20` | 64 | Firmware info |

## Future virtual device identity

| Field | Value |
|---|---|
| Guest vendor | `0x054C` (USB DualSense identity games bind on) |
| Guest product | `0x0CE6` |
| Nimbus-owned alternate | `0x4E42` / `0x1005` |
| Version | `0x0100` |
| Product string | `Wireless Controller` |
| Serial | `NIMBUZZ-DUALSENSE-<slot>` |

The virtual descriptor publishes the same **usages and report sizes** as the
USB input map above so HID clients can bind by layout. Guest VID/PID is the
USB DualSense pair because SDL, hidapi, and most PC games match `054C:0CE6`.
Serial numbers stay Nimbus-owned so a physical DualSense plugged into the VM
is never used as the injection sink.

## DualShock 4 virtual identity

| Field | Value |
|---|---|
| Guest vendor | `0x054C` |
| Guest product | `0x05C4` (USB DualShock 4) |
| Serial | `NIMBUZZ-DS4-<slot>` |
| Input report | USB DualShock 4 `0x01`, 64 bytes (sticks, hat+buttons, L2/R2) |

## Xbox virtual identity

| Field | Value |
|---|---|
| Guest vendor | `0x045E` (Microsoft) |
| Guest product | `0x028E` (Xbox 360 controller) |
| Serial | `NIMBUZZ-XBOX-<slot>` |
| Input report | 16-byte generic game pad layout with Xbox strings |

Xbox HID is not XUSB/XInput. Games that require an XInput slot use ViGEm Xbox
360 first; this UMDF device is the fallback when ViGEm cannot create a target.
