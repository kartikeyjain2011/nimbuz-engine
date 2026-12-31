/*++

Copyright (c) NimbusPlay. All rights reserved.

Module Name:

    DualSenseHid.h

Abstract:

    Native HID profiles for the Nimbuzz UMDF minidriver. HidProfile selects
    guest identity and report layout:

      0 GENERIC     — NimbusPlay 4E42:1001, 16-byte generic game pad
      1 DUALSENSE   — USB DualSense 054C:0CE6, 64-byte DualSense USB input
      2 DUALSHOCK4  — USB DualShock 4 054C:05C4, 64-byte DualShock 4 USB input
      3 XBOX        — Xbox 360 HID 045E:028E, same 16-byte layout as GENERIC

    Serial numbers stay Nimbus-owned so a physical pad plugged into the guest
    is never opened as the injection sink.

--*/

#pragma once

#define NIMBUS_HID_PROFILE_GENERIC              0
#define NIMBUS_HID_PROFILE_DUALSENSE            1
#define NIMBUS_HID_PROFILE_DUALSHOCK4           2
#define NIMBUS_HID_PROFILE_XBOX                 3
#define NIMBUS_GAMEPAD_PROFILE_VALUE_NAME       L"HidProfile"

#define NIMBUS_DUALSENSE_GUEST_VID              0x054C
#define NIMBUS_DUALSENSE_GUEST_PID              0x0CE6
#define NIMBUS_DUALSENSE_VERSION                0x0100

#define NIMBUS_DUALSENSE_INPUT_REPORT_ID        0x01
#define NIMBUS_DUALSENSE_CONTROL_REPORT_ID      0x80
#define NIMBUS_DUALSENSE_PAYLOAD_SIZE_CB        63
#define NIMBUS_DUALSENSE_REPORT_SIZE_CB         64

#define NIMBUS_DUALSENSE_MANUFACTURER_STRING    L"Sony Interactive Entertainment"
#define NIMBUS_DUALSENSE_PRODUCT_STRING         L"Wireless Controller"
#define NIMBUS_DUALSENSE_DEVICE_STRING          L"Wireless Controller"
#define NIMBUS_DUALSENSE_SERIAL_PREFIX          L"NIMBUZZ-DUALSENSE-"

#define NIMBUS_DS4_GUEST_VID                    0x054C
#define NIMBUS_DS4_GUEST_PID                    0x05C4
#define NIMBUS_DS4_VERSION                      0x0100
#define NIMBUS_DS4_MANUFACTURER_STRING          L"Sony Interactive Entertainment"
#define NIMBUS_DS4_PRODUCT_STRING               L"Wireless Controller"
#define NIMBUS_DS4_DEVICE_STRING                L"Wireless Controller"
#define NIMBUS_DS4_SERIAL_PREFIX                L"NIMBUZZ-DS4-"

#define NIMBUS_XBOX_GUEST_VID                   0x045E
#define NIMBUS_XBOX_GUEST_PID                   0x028E
#define NIMBUS_XBOX_VERSION                     0x0114
#define NIMBUS_XBOX_MANUFACTURER_STRING         L"Microsoft"
#define NIMBUS_XBOX_PRODUCT_STRING              L"Controller (Xbox 360 For Windows)"
#define NIMBUS_XBOX_DEVICE_STRING               L"Controller (Xbox 360 For Windows)"
#define NIMBUS_XBOX_SERIAL_PREFIX               L"NIMBUZZ-XBOX-"

#include <pshpack1.h>

typedef struct _NIMBUS_DUALSENSE_INPUT_REPORT {
    UCHAR ReportId;
    UCHAR Payload[NIMBUS_DUALSENSE_PAYLOAD_SIZE_CB];
} NIMBUS_DUALSENSE_INPUT_REPORT, *PNIMBUS_DUALSENSE_INPUT_REPORT;

typedef struct _NIMBUS_DUALSENSE_CONTROL_REPORT {
    UCHAR ReportId;
    UCHAR Payload[NIMBUS_DUALSENSE_PAYLOAD_SIZE_CB];
} NIMBUS_DUALSENSE_CONTROL_REPORT, *PNIMBUS_DUALSENSE_CONTROL_REPORT;

#include <poppack.h>

C_ASSERT(sizeof(NIMBUS_DUALSENSE_INPUT_REPORT) == NIMBUS_DUALSENSE_REPORT_SIZE_CB);
C_ASSERT(sizeof(NIMBUS_DUALSENSE_CONTROL_REPORT) == NIMBUS_DUALSENSE_REPORT_SIZE_CB);

extern const HID_REPORT_DESCRIPTOR g_NimbusDualSenseReportDescriptor[];
extern const HID_DESCRIPTOR        g_NimbusDualSenseHidDescriptor;
extern const HID_REPORT_DESCRIPTOR g_NimbusDualShock4ReportDescriptor[];
extern const HID_DESCRIPTOR        g_NimbusDualShock4HidDescriptor;
