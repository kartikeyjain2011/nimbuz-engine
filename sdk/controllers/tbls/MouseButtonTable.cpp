/*
 * NimbusStream SDK — Mouse Button Code Table Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MouseButtonTable.h"

// Windows MOUSEEVENTF flags
#define ME_LEFTDOWN     0x0002
#define ME_LEFTUP       0x0004
#define ME_RIGHTDOWN    0x0008
#define ME_RIGHTUP      0x0010
#define ME_MIDDLEDOWN   0x0020
#define ME_MIDDLEUP     0x0040
#define ME_XDOWN        0x0080
#define ME_XUP          0x0100

// Linux evdev button codes
#define EV_BTN_LEFT     0x110
#define EV_BTN_RIGHT    0x111
#define EV_BTN_MIDDLE   0x112
#define EV_BTN_SIDE     0x113
#define EV_BTN_EXTRA    0x114

namespace nsdk::ctls
{
    uint16_t MouseButtonTable::ToWindowsFlag(MouseButtonCode button, bool down)
    {
        switch (button)
        {
        case MouseButtonCode::Left:   return down ? ME_LEFTDOWN : ME_LEFTUP;
        case MouseButtonCode::Right:  return down ? ME_RIGHTDOWN : ME_RIGHTUP;
        case MouseButtonCode::Middle: return down ? ME_MIDDLEDOWN : ME_MIDDLEUP;
        case MouseButtonCode::Side1:  return down ? ME_XDOWN : ME_XUP;
        case MouseButtonCode::Side2:  return down ? ME_XDOWN : ME_XUP;
        default: return 0;
        }
    }

    uint16_t MouseButtonTable::ToEvdevCode(MouseButtonCode button)
    {
        switch (button)
        {
        case MouseButtonCode::Left:   return EV_BTN_LEFT;
        case MouseButtonCode::Right:  return EV_BTN_RIGHT;
        case MouseButtonCode::Middle: return EV_BTN_MIDDLE;
        case MouseButtonCode::Side1:  return EV_BTN_SIDE;
        case MouseButtonCode::Side2:  return EV_BTN_EXTRA;
        default: return 0;
        }
    }

    uint8_t MouseButtonTable::ToX11Button(MouseButtonCode button)
    {
        switch (button)
        {
        case MouseButtonCode::Left:   return 1;
        case MouseButtonCode::Middle: return 2;
        case MouseButtonCode::Right:  return 3;
        case MouseButtonCode::Side1:  return 8;
        case MouseButtonCode::Side2:  return 9;
        default: return 0;
        }
    }

    MouseButtonCode MouseButtonTable::FromEvdevCode(uint16_t code)
    {
        switch (code)
        {
        case EV_BTN_LEFT:   return MouseButtonCode::Left;
        case EV_BTN_RIGHT:  return MouseButtonCode::Right;
        case EV_BTN_MIDDLE: return MouseButtonCode::Middle;
        case EV_BTN_SIDE:   return MouseButtonCode::Side1;
        case EV_BTN_EXTRA:  return MouseButtonCode::Side2;
        default: return MouseButtonCode::Count;
        }
    }

} // namespace nsdk::ctls
