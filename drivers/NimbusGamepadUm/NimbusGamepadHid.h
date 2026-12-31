/*++

Copyright (c) NimbusPlay. All rights reserved.

Module Name:

    NimbusGamepadHid.h

Abstract:

    HID contract for the Nimbuzz virtual game pad: device attributes, report
    identifiers, the on-the-wire layout of every report, and the descriptors
    returned for IOCTL_HID_GET_DEVICE_DESCRIPTOR and
    IOCTL_HID_GET_REPORT_DESCRIPTOR.

    This device is a NimbusPlay-owned generic HID game pad. It does not emulate,
    identify as, or claim compatibility with any licensed console peripheral.

Environment:

    User mode (UMDF 2)

--*/

#pragma once

typedef UCHAR HID_REPORT_DESCRIPTOR, *PHID_REPORT_DESCRIPTOR;

//
// Device attributes returned for IOCTL_HID_GET_DEVICE_ATTRIBUTES.
//
// This VID/PID pair is NimbusPlay's own software identity for virtual input
// devices. It must never be replaced with an identifier belonging to another
// organization: doing so would make the device claim to be hardware it is not.
//
#define NIMBUS_GAMEPAD_VID                      0x4E42
#define NIMBUS_GAMEPAD_PID                      0x1001
#define NIMBUS_GAMEPAD_VERSION                  0x0100

//
// Report identifiers. Report 1 carries game pad state up to the HID class
// driver; report 2 is the sideband channel the host stream service uses to push
// state down. A HID minidriver cannot expose custom IOCTLs or WMI, so a
// vendor-defined report is the supported way to talk to it. Report 2 sits in its
// own top-level collection so the INF can restrict access to it.
//
#define NIMBUS_GAMEPAD_INPUT_REPORT_ID          0x01
#define NIMBUS_GAMEPAD_CONTROL_REPORT_ID        0x02

//
// Button bits, in the order the report descriptor declares Button 1..11.
// Labels are deliberately neutral (compass positions rather than vendor glyphs);
// mapping a source device's labels onto these bits is the host's job.
//
// NIMBUS_GAMEPAD_STATE::Buttons0 - Buttons 1..8
//
#define NIMBUS_GAMEPAD_BUTTON_FACE_SOUTH        0x01
#define NIMBUS_GAMEPAD_BUTTON_FACE_EAST         0x02
#define NIMBUS_GAMEPAD_BUTTON_FACE_WEST         0x04
#define NIMBUS_GAMEPAD_BUTTON_FACE_NORTH        0x08
#define NIMBUS_GAMEPAD_BUTTON_SHOULDER_LEFT     0x10
#define NIMBUS_GAMEPAD_BUTTON_SHOULDER_RIGHT    0x20
#define NIMBUS_GAMEPAD_BUTTON_VIEW              0x40
#define NIMBUS_GAMEPAD_BUTTON_MENU              0x80

//
// NIMBUS_GAMEPAD_STATE::Buttons1 - Buttons 9..11, remaining bits are padding
//
#define NIMBUS_GAMEPAD_BUTTON_THUMB_LEFT        0x01
#define NIMBUS_GAMEPAD_BUTTON_THUMB_RIGHT       0x02
#define NIMBUS_GAMEPAD_BUTTON_GUIDE             0x04

//
// Hat switch positions. The report descriptor declares logical 0..7 with the
// null-state flag set, so any value outside that range reads as centered.
//
#define NIMBUS_GAMEPAD_HAT_NORTH                0
#define NIMBUS_GAMEPAD_HAT_NORTHEAST            1
#define NIMBUS_GAMEPAD_HAT_EAST                 2
#define NIMBUS_GAMEPAD_HAT_SOUTHEAST            3
#define NIMBUS_GAMEPAD_HAT_SOUTH                4
#define NIMBUS_GAMEPAD_HAT_SOUTHWEST            5
#define NIMBUS_GAMEPAD_HAT_WEST                 6
#define NIMBUS_GAMEPAD_HAT_NORTHWEST            7
#define NIMBUS_GAMEPAD_HAT_CENTERED             8

//
// Axis and trigger extents, matching the logical minimum/maximum declared in the
// report descriptor.
//
#define NIMBUS_GAMEPAD_AXIS_MIN                 (-32768)
#define NIMBUS_GAMEPAD_AXIS_CENTER              0
#define NIMBUS_GAMEPAD_AXIS_MAX                 32767
#define NIMBUS_GAMEPAD_TRIGGER_MIN              0
#define NIMBUS_GAMEPAD_TRIGGER_MAX              255

#include <pshpack1.h>

/*++

    Input report 1 wire layout - 16 bytes total, all fields byte aligned so the
    host can populate a NIMBUS_GAMEPAD_STATE directly with no bit packing.

    Off  Size  Field           HID usage                        Range
    ---  ----  --------------  -------------------------------  ---------------
      0     1  ReportId        (report ID prefix)               0x01
      1     1  Buttons0        Button 1..8                      bit per button
      2     1  Buttons1        Button 9..11 in bits 0..2,       bit per button
                               bits 3..7 constant padding
      3     1  HatSwitch       Hat Switch in bits 0..3,         0..7, 8 = null
                               bits 4..7 constant padding
      4     2  LeftThumbX      Generic Desktop X                -32768..32767
      6     2  LeftThumbY      Generic Desktop Y                -32768..32767
      8     2  RightThumbX     Generic Desktop Rx               -32768..32767
     10     2  RightThumbY     Generic Desktop Ry               -32768..32767
     12     1  LeftTrigger     Generic Desktop Z                0..255
     13     1  RightTrigger    Generic Desktop Rz               0..255
     14     2  Reserved        constant padding                 must be zero

    Axes are 16-bit signed so a centered stick is exactly zero and so host input
    needs no requantization: the range matches the thumbstick range carried by
    the platform's controller stack. Triggers are 8-bit unsigned for the same
    reason.

    Every axis stays on the Generic Desktop page, with the right stick on Rx/Ry
    and the triggers on Z/Rz. Windows.Gaming.Input does not classify a HID game
    pad by usage assignment at all - beyond the Generic Desktop / Game Pad
    top-level collection that gates enumeration, it maps controls from registry
    data under Control\GameInput\Devices keyed by array index. What the usage
    choice does decide is whether other consumers see the axes: Unity's HID
    fallback creates a control only for Button and Generic Desktop usages, and
    DirectInput has named axis GUIDs only for X/Y/Z/Rx/Ry/Rz. Rx/Ry for the
    right stick is also the convention Microsoft documents for XUSB devices.

    Per the HID usage tables the Y axes increase downwards, so a host translating
    from an input source whose Y increases upwards must negate before filling
    LeftThumbY/RightThumbY.

    Reserved bytes are declared as constant padding in the report descriptor so
    the report length stays fixed while leaving room to grow.

--*/
typedef struct _NIMBUS_GAMEPAD_STATE {

    UCHAR   Buttons0;
    UCHAR   Buttons1;
    UCHAR   HatSwitch;
    SHORT   LeftThumbX;
    SHORT   LeftThumbY;
    SHORT   RightThumbX;
    SHORT   RightThumbY;
    UCHAR   LeftTrigger;
    UCHAR   RightTrigger;
    UCHAR   Reserved[2];

} NIMBUS_GAMEPAD_STATE, *PNIMBUS_GAMEPAD_STATE;

//
// Input report delivered to the HID class driver for IOCTL_HID_READ_REPORT and
// IOCTL_UMDF_HID_GET_INPUT_REPORT.
//
typedef struct _NIMBUS_GAMEPAD_INPUT_REPORT {

    UCHAR                   ReportId;
    NIMBUS_GAMEPAD_STATE    State;

} NIMBUS_GAMEPAD_INPUT_REPORT, *PNIMBUS_GAMEPAD_INPUT_REPORT;

//
// Output report the host stream service sends with HidD_SetOutputReport on the
// control collection to publish a new state. The payload is byte-identical to
// the input report payload. There is deliberately no read-back: an output report
// has no get path, so a caller that can write the state still cannot read it.
//
typedef struct _NIMBUS_GAMEPAD_CONTROL_REPORT {

    UCHAR                   ReportId;
    NIMBUS_GAMEPAD_STATE    State;

} NIMBUS_GAMEPAD_CONTROL_REPORT, *PNIMBUS_GAMEPAD_CONTROL_REPORT;

#include <poppack.h>

//
// STATE_SIZE_CB is the payload the report descriptor declares, which excludes the
// report ID byte. REPORT_SIZE_CB is the full size on the wire, including it.
//
#define NIMBUS_GAMEPAD_STATE_SIZE_CB    ((USHORT)sizeof(NIMBUS_GAMEPAD_STATE))
#define NIMBUS_GAMEPAD_REPORT_SIZE_CB   ((USHORT)sizeof(NIMBUS_GAMEPAD_INPUT_REPORT))

//
// The wire layout documented above is load bearing: hidclass rejects reports
// whose length disagrees with the report descriptor, and the host fills these
// structures by offset.
//
C_ASSERT(NIMBUS_GAMEPAD_STATE_SIZE_CB == 15);
C_ASSERT(NIMBUS_GAMEPAD_REPORT_SIZE_CB == 16);
C_ASSERT(sizeof(NIMBUS_GAMEPAD_CONTROL_REPORT) == NIMBUS_GAMEPAD_REPORT_SIZE_CB);
C_ASSERT(FIELD_OFFSET(NIMBUS_GAMEPAD_INPUT_REPORT, State.Buttons0) == 1);
C_ASSERT(FIELD_OFFSET(NIMBUS_GAMEPAD_INPUT_REPORT, State.HatSwitch) == 3);
C_ASSERT(FIELD_OFFSET(NIMBUS_GAMEPAD_INPUT_REPORT, State.LeftThumbX) == 4);
C_ASSERT(FIELD_OFFSET(NIMBUS_GAMEPAD_INPUT_REPORT, State.RightThumbY) == 10);
C_ASSERT(FIELD_OFFSET(NIMBUS_GAMEPAD_INPUT_REPORT, State.LeftTrigger) == 12);
C_ASSERT(FIELD_OFFSET(NIMBUS_GAMEPAD_INPUT_REPORT, State.Reserved) == 14);

//
// HID strings reported for IOCTL_HID_GET_STRING and IOCTL_HID_GET_INDEXED_STRING.
// The serial number is built per device from the player slot, so it lives in the
// device context rather than here.
//
// A HID string is at most 126 characters plus its terminator.
#define NIMBUS_GAMEPAD_MAX_STRING_CCH           126

#define NIMBUS_GAMEPAD_MANUFACTURER_STRING      L"NimbusPlay"
#define NIMBUS_GAMEPAD_PRODUCT_STRING           L"Nimbuzz Virtual Game Pad"
#define NIMBUS_GAMEPAD_DEVICE_STRING            L"Nimbuzz Virtual Game Pad"
#define NIMBUS_GAMEPAD_DEVICE_STRING_INDEX      5
#define NIMBUS_GAMEPAD_SERIAL_PREFIX            L"NIMBUZZ-GAMEPAD-"
#define NIMBUS_GAMEPAD_SERIAL_CCH               32

C_ASSERT(NIMBUS_GAMEPAD_SERIAL_CCH <= NIMBUS_GAMEPAD_MAX_STRING_CCH);
C_ASSERT(RTL_NUMBER_OF(NIMBUS_GAMEPAD_PRODUCT_STRING) <= NIMBUS_GAMEPAD_MAX_STRING_CCH);

//
// Player slot. Each slot is a separate root-enumerated devnode; the slot index
// comes from the PlayerSlot value under the device's hardware key, which the
// provisioning tool writes when it creates the devnode. The INF seeds slot 0 so
// a hand-installed device still reports a well-formed serial number.
//
#define NIMBUS_GAMEPAD_SLOT_VALUE_NAME          L"PlayerSlot"
#define NIMBUS_GAMEPAD_MAX_PLAYER_SLOT          7

extern const HID_REPORT_DESCRIPTOR  g_NimbusGamepadReportDescriptor[];
extern const HID_DESCRIPTOR         g_NimbusGamepadHidDescriptor;
