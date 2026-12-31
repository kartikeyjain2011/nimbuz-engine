# Test plan

## Automated (Phase 1)

| Suite | Covers |
|---|---|
| `nimbus_dualsense_parser_tests` | Every button press/release, sticks, triggers, hat, touch, IMU, battery, short/unknown/invalid reports, BT CRC reject |
| `nimbus_controller_protocol_tests` | Encode/decode, duplicate, gap, stale, malformed, neutralize |

Run: `ctest --test-dir <build> --output-on-failure`

## Hardware (manual)

1. USB DualSense: `--list` then `--live 0`. Press every button; confirm
   diagnostics. Unplug: state goes Neutral. Replug: capture resumes.
2. Bluetooth DualSense: same, plus CRC path (report `0x31`).
3. Two pads: two device IDs, independent sequences.
4. Controller already plugged before the tool starts, and plugged after.

## Later phases

Virtual device create/remove, output rumble loopback, cloud packet loss,
sleep/wake, installer, signing. Compatibility matrix lives in
`COMPATIBILITY.md` once a virtual HID exists.

## Benchmark

`NimbusControllerBenchmark.exe` is Phase 8. Do not publish a fixed
end-to-end latency number until T1–T5 are measured on hardware.
