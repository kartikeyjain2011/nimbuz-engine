# Threat model

## Assets

- Session integrity (no outsider injecting sticks/buttons into a game).
- Player privacy (no durable controller identity on the wire).
- Host stability (no crash from a malformed report or packet).
- Physical device exclusivity (no duplicate input while Nimbus owns the pad).

## Trust boundaries

| Boundary | Trust |
|---|---|
| Physical HID report | Untrusted length/content; validate then parse |
| Nimbus protocol packet | Untrusted until session-authenticated |
| Virtual HID output from a game | Untrusted; never crash the agent |
| Kernel/user shared buffer (later) | Always untrusted in kernel |

## Controls in Phase 1

- Length and report-ID checks before any field read.
- Bluetooth CRC-32 on report `0x31`.
- Protocol magic/version/size/sequence checks.
- No VID/PID/serial/HID path in protocol payloads.
- Neutralize on parse failure after a live device is open (no stuck buttons).

## Out of scope (must not be built)

- Injecting into game processes.
- Hooking anti-cheat.
- Impersonating Sony USB identity on the virtual device without a separate
  legal and USB-IF review.
- Accepting controller packets from an unauthenticated network socket.

## Residual risk

Games or anti-cheat that refuse virtual HID devices will fail closed. That
is documented as a compatibility limit, not something to bypass.
