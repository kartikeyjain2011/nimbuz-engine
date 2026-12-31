# Architecture

**Module:** Nimbus DualSense Driver v0.1  
**Protocol:** Nimbus Controller Protocol v1  
**Virtual HID interface:** planned v1 (not in this tree yet)

## End-to-end (target)

```text
Physical DualSense
       │
       ▼
Nimbus Input Capture          client, user mode
       │
       ▼
Nimbus Controller Core        platform-neutral
       │  buttons / sticks / triggers / touch / IMU / battery
       ▼
Nimbus Controller Protocol    compact binary, latest-state
       │
       ▼
Nimbus Cloud Agent            session VM, user mode
       │
       ▼
Virtual DualSense HID         Nimbus identity, DualSense report layout
       │
       ▼
Windows → Game
```

Output (later phase): Game → virtual HID output report → agent → protocol →
client → physical DualSense. Speaker/audio uses a separate channel so it
cannot stall the input path.

## What Phase 1 implements

| Layer | Status |
|---|---|
| Physical USB/BT detection | Windows HID enumeration |
| Async HID capture | Windows overlapped ReadFile |
| Parser (USB 64 / BT 78) | Done, unit tested |
| `NimbusControllerState` | Done |
| Controller core + timestamps | Done |
| Protocol encode/validate | Done, not yet on WebRTC |
| Diagnostics | Console tool |
| Virtual HID / kernel | Not started — see DRIVER.md |
| Cloud agent | Not started |

## Design rules

1. Kernel mode stays empty until Phase 3. Networking, parsing, and policy
   stay in user mode.
2. Device identity, HID descriptor, and protocol are separate. Physical
   Sony VID/PID is used only to *find* a real pad. The future virtual
   device uses Nimbus VID `0x4E42` / PID `0x1005`.
3. DualSense is a backend of `NimbusControllerCore`. Xbox and generic HID
   backends can share the same state and protocol later.
4. Latest controller state beats an old packet. A stale or dead session
   always neutralizes sticks, triggers, and buttons.
5. No XInput conversion unless a later compatibility layer asks for it.
6. No game-process injection, no anti-cheat hooks.

## Latency model

Timestamps are microseconds, monotonic on each hop:

| Tag | Meaning |
|---|---|
| T1 | Physical HID report received |
| T2 | Parser produced `NimbusControllerState` |
| T3 | Protocol packet ready to send |
| T4 | Cloud agent accepted packet (later) |
| T5 | Virtual HID submit (later) |

Phase 1 records T1–T3. Do not claim an end-to-end budget until T4/T5 exist
and are measured on hardware.

Avoid large queues, JSON on the hot path, and sleep-based polling.

## Failure / recovery

```text
         ┌──────────┐
         │ Disconnected
         └────┬─────┘
              │ enumerate / open
              ▼
         ┌──────────┐
    ┌───▶│ Capturing │── report error / removal ──┐
    │    └────┬─────┘                             │
    │         │ timeout / transport loss          │
    │         ▼                                   │
    │    ┌──────────┐                             │
    └───│ Neutral  │◀─────────────────────────────┘
         └──────────┘
              │ reconnect
              ▼
         Capturing
```

Neutral means: every button released, sticks 0x80, triggers 0, haptics off.
A client crash, agent crash, or service stop must reach Neutral without a
stuck button.

## Windows driver plan (later)

Phase 3 adds a UMDF HID minidriver only large enough to publish input
reports and receive output reports. The cloud agent writes state through a
restricted vendor collection, same pattern as `NimbusGamepadUm`. VHF, if
used, is kernel-mode per Microsoft Learn and is not required for Phase 1.
