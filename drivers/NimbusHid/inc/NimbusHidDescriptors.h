/*++

NimbusStream Virtual HID Driver — HID report descriptor.

Single virtual HID device exposing two top-level collections:
  Report ID 0x01  Keyboard  (input: 8 modifier bits + reserved + 6-key array;
                             output: 5 LED bits + 3 pad)   <- Waratah keyboard.wara
  Report ID 0x02  Mouse     (input: 5 buttons + 3 pad, 16-bit rel X/Y,
                             8-bit V-wheel, 8-bit H-wheel/AC Pan) <- mouse.wara (extended)

Byte layout matches NimbusHidProtocol.h:
  NIMBUS_HID_KEYBOARD_REPORT  = ReportId + Modifiers(1) + Reserved(1) + Keys[6]  (input 8B excl id)
  NIMBUS_HID_KEYBOARD_LED_REPORT = ReportId + Leds(1)                            (output 1B excl id)
  NIMBUS_HID_MOUSE_REPORT     = ReportId + Buttons(1) + X(2) + Y(2) + Wheel(1) + HWheel(1) (input 7B excl id)

Descriptor item bytes follow the USB HID 1.11 spec and the canonical
boot-compatible keyboard / mouse collections (verified against the
microsoft/hidtools Waratah samples keyboard.wara + mouse.wara). ASCII only.

MIT License — Copyright (c) 2025 NimbusPlay
--*/

#ifndef NIMBUS_HID_DESCRIPTORS_H
#define NIMBUS_HID_DESCRIPTORS_H

//
// Combined HID Report Descriptor for the Nimbus virtual keyboard + mouse.
//
static const unsigned char g_NimbusHidReportDescriptor[] =
{
    // ---- Keyboard collection (Report ID 0x01) ----
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x06,        // Usage (Keyboard)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x01,        //   Report ID (1)
    // Modifier byte: 8 variable bits, usages 0xE0..0xE7 (LCtrl..Right GUI)
    0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0,        //   Usage Minimum (Keyboard LeftControl)
    0x29, 0xE7,        //   Usage Maximum (Keyboard Right GUI)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x08,        //   Report Count (8)
    0x81, 0x02,        //   Input (Data,Var,Abs)            ; 1 byte modifiers
    // Reserved byte (constant)
    0x95, 0x01,        //   Report Count (1)
    0x75, 0x08,        //   Report Size (8)
    0x81, 0x03,        //   Input (Const,Var,Abs)           ; 1 byte reserved
    // LED output report: 5 LED bits + 3 pad
    0x05, 0x08,        //   Usage Page (LEDs)
    0x19, 0x01,        //   Usage Minimum (Num Lock)
    0x29, 0x05,        //   Usage Maximum (Kana)
    0x95, 0x05,        //   Report Count (5)
    0x75, 0x01,        //   Report Size (1)
    0x91, 0x02,        //   Output (Data,Var,Abs)           ; 5 LED bits
    0x95, 0x01,        //   Report Count (1)
    0x75, 0x03,        //   Report Size (3)
    0x91, 0x03,        //   Output (Const,Var,Abs)          ; 3 LED pad bits
    // Key array: 6 simultaneous key usages (0x00..0x65)
    0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
    0x19, 0x00,        //   Usage Minimum (0)
    0x29, 0x65,        //   Usage Maximum (0x65)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x65,        //   Logical Maximum (0x65)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x06,        //   Report Count (6)
    0x81, 0x00,        //   Input (Data,Array,Abs)          ; 6 key bytes
    0xC0,              // End Collection

    // ---- Mouse collection (Report ID 0x02) ----
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x02,        //   Report ID (2)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    // Buttons 1..5
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1)
    0x29, 0x05,        //     Usage Maximum (Button 5)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x95, 0x05,        //     Report Count (5)
    0x75, 0x01,        //     Report Size (1)
    0x81, 0x02,        //     Input (Data,Var,Abs)          ; 5 button bits
    0x95, 0x01,        //     Report Count (1)
    0x75, 0x03,        //     Report Size (3)
    0x81, 0x03,        //     Input (Const,Var,Abs)         ; 3 pad bits
    // X, Y — 16-bit relative
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x16, 0x00, 0x80,  //     Logical Minimum (-32768)
    0x26, 0xFF, 0x7F,  //     Logical Maximum (32767)
    0x75, 0x10,        //     Report Size (16)
    0x95, 0x02,        //     Report Count (2)
    0x81, 0x06,        //     Input (Data,Var,Rel)          ; X,Y (4 bytes)
    // Vertical wheel — 8-bit relative
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x06,        //     Input (Data,Var,Rel)          ; wheel (1 byte)
    // Horizontal wheel (AC Pan) — Consumer page, 8-bit relative
    0x05, 0x0C,        //     Usage Page (Consumer)
    0x0A, 0x38, 0x02,  //     Usage (AC Pan)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x06,        //     Input (Data,Var,Rel)          ; hwheel (1 byte)
    0xC0,              //   End Collection (Physical)
    0xC0               // End Collection (Application)
};

#endif // NIMBUS_HID_DESCRIPTORS_H
