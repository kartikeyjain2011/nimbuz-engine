/*++

NimbusStream Virtual HID Driver — shared user/kernel protocol contract.

This header is shared between:
  - the KMDF VHF driver (kernel mode) under drivers/NimbusHid/driver/, and
  - the user-mode injector client (nsdk::ctls::svr::NimbusHidClient) used by
    WinKeyboardInjector / WinMouseInjector.

The user-mode server (NimbusStreamServer) opens the driver's control device
interface and writes desired keyboard/mouse state via IOCTL. The driver then
submits HID input reports to the system via the Virtual HID Framework (VHF)
so the OS sees a real hardware HID keyboard + mouse — delivered across ALL
sessions and ahead of the desktop/session layer (unlike SendInput).

Architecture mirrors Microsoft's vhidmini2 (HID minidriver shape) + VHF
(VhfReadReportSubmit injection). HID report layouts are generated 1:1 from the
microsoft/hidtools (Waratah) keyboard.wara + mouse.wara specs — see
NimbusHidDescriptors.h.

Report IDs (single virtual device, two top-level collections):
    0x01  Keyboard  (input: modifiers + 6-key array; output: LEDs)
    0x02  Mouse     (input: buttons + X/Y + V-wheel + H-wheel)

Environment: kernel mode (driver) + user mode (client). Pure C, ASCII only.

MIT License — Copyright (c) 2025 NimbusPlay
--*/

#ifndef NIMBUS_HID_PROTOCOL_H
#define NIMBUS_HID_PROTOCOL_H

#include <initguid.h>

//
// CTL_CODE / FILE_DEVICE_* / METHOD_* / FILE_*_ACCESS:
//   - user mode: <winioctl.h> (windows.h does not pull it in under
//     WIN32_LEAN_AND_MEAN), 
//   - kernel mode: already provided by <ntddk.h>/<wdm.h>.
//
#ifndef _KERNEL_MODE
#include <winioctl.h>
#endif

//
// Device interface GUID the user-mode client uses to open the control device.
// (Generated unique GUID for NimbusStream virtual HID control interface.)
//
// {6F1B8E22-3C4A-4F7D-9E10-7A2B5C9D1E40}
//
DEFINE_GUID(GUID_DEVINTERFACE_NIMBUS_HID,
    0x6f1b8e22, 0x3c4a, 0x4f7d, 0x9e, 0x10, 0x7a, 0x2b, 0x5c, 0x9d, 0x1e, 0x40);

//
// Virtual device identity (returned via IOCTL_HID_GET_DEVICE_ATTRIBUTES).
// VID 0x1D6B is the Linux Foundation vendor id commonly reused for virtual
// devices; PID/version are NimbusStream-specific.
//
#define NIMBUS_HID_VID          0x1D6B
#define NIMBUS_HID_PID          0x4E42      /* 'NB' — NimbusStream virtual HID */
#define NIMBUS_HID_VERSION      0x0100

//
// Report IDs.
//
#define NIMBUS_HID_REPORT_ID_KEYBOARD   0x01
#define NIMBUS_HID_REPORT_ID_MOUSE      0x02

//
// Custom control-device IOCTL: user mode -> driver, carrying one input report
// to inject. FILE_DEVICE_KEYBOARD (0x0b) base; METHOD_BUFFERED; write access.
//
#define NIMBUS_HID_IOCTL_BASE   0x800
#define IOCTL_NIMBUS_HID_SUBMIT_INPUT \
    CTL_CODE(FILE_DEVICE_KEYBOARD, NIMBUS_HID_IOCTL_BASE + 0x01, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#include <pshpack1.h>

//
// Keyboard input report (Report ID 0x01) — matches Waratah keyboard.wara:
//   8 modifier bits (Keyboard LeftControl..Right GUI, usages 0xE0..0xE7),
//   followed by a 6-byte key-usage array (boot-keyboard compatible; Windows
//   delivers array keys, supports rollover). LEDs are an OUTPUT report.
//
typedef struct _NIMBUS_HID_KEYBOARD_REPORT
{
    unsigned char ReportId;     // = NIMBUS_HID_REPORT_ID_KEYBOARD
    unsigned char Modifiers;    // bit0 LCtrl..bit7 RGUI (HID usage 0xE0..0xE7)
    unsigned char Reserved;     // constant 0 (boot-keyboard layout)
    unsigned char Keys[6];      // up to 6 concurrent key usages (0x00..0x65)
} NIMBUS_HID_KEYBOARD_REPORT, *PNIMBUS_HID_KEYBOARD_REPORT;

//
// Keyboard output report (Report ID 0x01) — LED state from the OS (Num/Caps/
// Scroll/Compose/Kana). 5 LED bits packed into one byte. Driver consumes via
// the HID output/SetOutputReport path; user mode may read it back.
//
typedef struct _NIMBUS_HID_KEYBOARD_LED_REPORT
{
    unsigned char ReportId;     // = NIMBUS_HID_REPORT_ID_KEYBOARD
    unsigned char Leds;         // bit0 NumLock..bit4 Kana
} NIMBUS_HID_KEYBOARD_LED_REPORT, *PNIMBUS_HID_KEYBOARD_LED_REPORT;

//
// Mouse input report (Report ID 0x02) — matches mouse.wara, extended for
// enterprise completeness: 5 buttons, 16-bit relative X/Y (high-res), 8-bit
// vertical wheel and 8-bit horizontal wheel (AC Pan).
//
typedef struct _NIMBUS_HID_MOUSE_REPORT
{
    unsigned char  ReportId;    // = NIMBUS_HID_REPORT_ID_MOUSE
    unsigned char  Buttons;     // bit0 L, bit1 R, bit2 M, bit3 X1, bit4 X2
    short          X;           // relative, signed 16-bit
    short          Y;           // relative, signed 16-bit
    char           Wheel;       // relative vertical wheel, signed 8-bit
    char           HWheel;      // relative horizontal wheel (AC Pan), signed 8-bit
} NIMBUS_HID_MOUSE_REPORT, *PNIMBUS_HID_MOUSE_REPORT;

#include <poppack.h>

//
// Button bit masks (mouse).
//
#define NIMBUS_HID_MOUSE_BTN_LEFT     0x01
#define NIMBUS_HID_MOUSE_BTN_RIGHT    0x02
#define NIMBUS_HID_MOUSE_BTN_MIDDLE   0x04
#define NIMBUS_HID_MOUSE_BTN_X1       0x08
#define NIMBUS_HID_MOUSE_BTN_X2       0x10

//
// Keyboard modifier bit masks (HID usages 0xE0..0xE7).
//
#define NIMBUS_HID_KBD_MOD_LCTRL      0x01
#define NIMBUS_HID_KBD_MOD_LSHIFT     0x02
#define NIMBUS_HID_KBD_MOD_LALT       0x04
#define NIMBUS_HID_KBD_MOD_LGUI       0x08
#define NIMBUS_HID_KBD_MOD_RCTRL      0x10
#define NIMBUS_HID_KBD_MOD_RSHIFT     0x20
#define NIMBUS_HID_KBD_MOD_RALT       0x40
#define NIMBUS_HID_KBD_MOD_RGUI       0x80

#endif // NIMBUS_HID_PROTOCOL_H
