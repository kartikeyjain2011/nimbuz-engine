# Virtual HID plan (Phase 3 — not implemented)

Phase 1 does not ship a driver. This note is the contract the later UMDF
package must meet.

## Stack

User-mode cloud agent encodes `NimbusControllerState` into a DualSense-shaped
USB input report and writes it to a **restricted vendor collection** on a
UMDF HID minidriver (same isolation idea as `NimbusGamepadUm` report 2).
The minidriver republishes report `0x01` to `hidclass`. Games read that
report. Output report `0x02` is completed back to the agent.

No networking in the driver. No parser in the driver. The driver copies
validated, fixed-size reports.

## Identity

Nimbus VID `0x4E42` is still used for the generic pad. Console guest identities
are selected by `HidProfile`:

| Profile | Hardware ID | Guest VID/PID | Serial |
|---|---|---|---|
| Generic | `root\NimbusGamepadUm` | `4E42:1001` | `NIMBUZZ-GAMEPAD-<slot>` |
| DualSense | `root\NimbusDualSenseUm` | `054C:0CE6` | `NIMBUZZ-DUALSENSE-<slot>` |
| DualShock 4 | `root\NimbusDualShock4Um` | `054C:05C4` | `NIMBUZZ-DS4-<slot>` |
| Xbox | `root\NimbusXboxUm` | `045E:028E` | `NIMBUZZ-XBOX-<slot>` |

See HID.md. Production installers must be attestation/WHQL signed; test
signing is development-only.

## Why not VHF first

Microsoft Learn documents VHF as a **kernel-mode** HID source in the current
release. UMDF keeps the attack surface in user mode, which matches the
spec's "smallest possible kernel" rule.
