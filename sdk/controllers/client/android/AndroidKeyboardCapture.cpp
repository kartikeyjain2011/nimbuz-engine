/*
 * NimbusStream SDK — Android Keyboard Capture Implementation
 * AMD ref: controllers/client/android/KeyboardControllerAndroid.cpp
 * Namespace: nsdk::ctls
 *
 * Full Android keyboard capture with comprehensive keycode-to-Windows
 * virtual key and scan code mapping. Processes AKEY_EVENT_ACTION_DOWN/UP
 * from the Android NDK input queue.
 *
 * AMD's KeyboardControllerAndroid has:
 *   - Complete AndroidToWindowsKeyMapping table: letters (A-Z), numbers (0-9),
 *     function keys (F1-F12), special keys (Space, Enter, Tab, Escape, etc.),
 *     modifiers (Shift, Ctrl, Alt, Meta with left/right variants),
 *     arrow keys, navigation (PgUp/PgDn/Home/End/Insert),
 *     punctuation, numpad (0-9 + operators + Enter + NumLock),
 *     lock keys (CapsLock, ScrollLock), system keys (Break, SysRq)
 *   - Extended key flag (0xE000) for keys that use extended scan codes
 *   - ProcessMessage: filter AINPUT_SOURCE_KEYBOARD + AINPUT_EVENT_TYPE_KEY,
 *     look up mapping, pack VK + scancode + flags into int64_t
 *   - ReleaseModifiers: force-release all modifier keys (for focus loss)
 *   - Event packing format: low16=VK, bits16-23=scancode, high32=flags
 *     (DEVICE_KEYBOARD_UP, DEVICE_KEYBOARD_EXTENDED)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "AndroidKeyboardCapture.h"
#include "../ControllerManager.h"
#include <android/input.h>
#include <android/keycodes.h>
#include <android/log.h>
#include <cstring>
#include <vector>

static constexpr const char* TRACE_SCOPE = "AndroidKeyboardCapture";

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Android keycode → Windows VK + scan code mapping
    // Matches AMD's g_AndroidToWindowsKeyTable exactly
    // -------------------------------------------------------------------------
    struct AndroidToWindowsKeyMapping
    {
        int androidKeyCode;
        int windowsVirtualKey;
        int windowsScanCode;
    };

    static const AndroidToWindowsKeyMapping g_KeyTable[] = {
        // Letters
        { AKEYCODE_A, 0x41, 0x1E }, { AKEYCODE_B, 0x42, 0x30 },
        { AKEYCODE_C, 0x43, 0x2E }, { AKEYCODE_D, 0x44, 0x20 },
        { AKEYCODE_E, 0x45, 0x12 }, { AKEYCODE_F, 0x46, 0x21 },
        { AKEYCODE_G, 0x47, 0x22 }, { AKEYCODE_H, 0x48, 0x23 },
        { AKEYCODE_I, 0x49, 0x17 }, { AKEYCODE_J, 0x4A, 0x24 },
        { AKEYCODE_K, 0x4B, 0x25 }, { AKEYCODE_L, 0x4C, 0x26 },
        { AKEYCODE_M, 0x4D, 0x32 }, { AKEYCODE_N, 0x4E, 0x31 },
        { AKEYCODE_O, 0x4F, 0x18 }, { AKEYCODE_P, 0x50, 0x19 },
        { AKEYCODE_Q, 0x51, 0x10 }, { AKEYCODE_R, 0x52, 0x13 },
        { AKEYCODE_S, 0x53, 0x1F }, { AKEYCODE_T, 0x54, 0x14 },
        { AKEYCODE_U, 0x55, 0x16 }, { AKEYCODE_V, 0x56, 0x2F },
        { AKEYCODE_W, 0x57, 0x11 }, { AKEYCODE_X, 0x58, 0x2D },
        { AKEYCODE_Y, 0x59, 0x15 }, { AKEYCODE_Z, 0x5A, 0x2C },

        // Numbers
        { AKEYCODE_0, 0x30, 0x0B }, { AKEYCODE_1, 0x31, 0x02 },
        { AKEYCODE_2, 0x32, 0x03 }, { AKEYCODE_3, 0x33, 0x04 },
        { AKEYCODE_4, 0x34, 0x05 }, { AKEYCODE_5, 0x35, 0x06 },
        { AKEYCODE_6, 0x36, 0x07 }, { AKEYCODE_7, 0x37, 0x08 },
        { AKEYCODE_8, 0x38, 0x09 }, { AKEYCODE_9, 0x39, 0x0A },

        // Function keys
        { AKEYCODE_F1,  0x70, 0x3B }, { AKEYCODE_F2,  0x71, 0x3C },
        { AKEYCODE_F3,  0x72, 0x3D }, { AKEYCODE_F4,  0x73, 0x3E },
        { AKEYCODE_F5,  0x74, 0x3F }, { AKEYCODE_F6,  0x75, 0x40 },
        { AKEYCODE_F7,  0x76, 0x41 }, { AKEYCODE_F8,  0x77, 0x42 },
        { AKEYCODE_F9,  0x78, 0x43 }, { AKEYCODE_F10, 0x79, 0x44 },
        { AKEYCODE_F11, 0x7A, 0x57 }, { AKEYCODE_F12, 0x7B, 0x58 },

        // Special keys
        { AKEYCODE_SPACE,       0x20, 0x39 },
        { AKEYCODE_ENTER,       0x0D, 0x1C },
        { AKEYCODE_TAB,         0x09, 0x0F },
        { AKEYCODE_ESCAPE,      0x1B, 0x01 },
        { AKEYCODE_DEL,         0x08, 0x0E },      // Backspace
        { AKEYCODE_FORWARD_DEL, 0x2E, 0xE053 },    // Delete (extended)

        // Modifiers (left/right variants with distinct scan codes)
        { AKEYCODE_SHIFT_LEFT,  0x10, 0x2A },
        { AKEYCODE_SHIFT_RIGHT, 0x10, 0x36 },
        { AKEYCODE_CTRL_LEFT,   0x11, 0x1D },
        { AKEYCODE_CTRL_RIGHT,  0x11, 0xE01D },    // Extended
        { AKEYCODE_ALT_LEFT,    0x12, 0x38 },
        { AKEYCODE_ALT_RIGHT,   0x12, 0xE038 },    // Extended (AltGr)
        { AKEYCODE_META_LEFT,   0x5B, 0xE05B },    // Left Windows (extended)
        { AKEYCODE_META_RIGHT,  0x5C, 0xE05C },    // Right Windows (extended)

        // Arrow keys (all extended)
        { AKEYCODE_DPAD_UP,    0x26, 0xE048 },
        { AKEYCODE_DPAD_DOWN,  0x28, 0xE050 },
        { AKEYCODE_DPAD_LEFT,  0x25, 0xE04B },
        { AKEYCODE_DPAD_RIGHT, 0x27, 0xE04D },

        // Navigation keys (all extended)
        { AKEYCODE_PAGE_UP,   0x21, 0xE049 },
        { AKEYCODE_PAGE_DOWN, 0x22, 0xE051 },
        { AKEYCODE_MOVE_HOME, 0x24, 0xE047 },
        { AKEYCODE_MOVE_END,  0x23, 0xE04F },
        { AKEYCODE_INSERT,    0x2D, 0xE052 },

        // Punctuation
        { AKEYCODE_COMMA,         0xBC, 0x33 },
        { AKEYCODE_PERIOD,        0xBE, 0x34 },
        { AKEYCODE_SLASH,         0xBF, 0x35 },
        { AKEYCODE_SEMICOLON,     0xBA, 0x27 },
        { AKEYCODE_APOSTROPHE,    0xDE, 0x28 },
        { AKEYCODE_LEFT_BRACKET,  0xDB, 0x1A },
        { AKEYCODE_RIGHT_BRACKET, 0xDD, 0x1B },
        { AKEYCODE_BACKSLASH,     0xDC, 0x2B },
        { AKEYCODE_GRAVE,         0xC0, 0x29 },
        { AKEYCODE_MINUS,         0xBD, 0x0C },
        { AKEYCODE_EQUALS,        0xBB, 0x0D },

        // Numpad
        { AKEYCODE_NUMPAD_0,        0x60, 0x52 },
        { AKEYCODE_NUMPAD_1,        0x61, 0x4F },
        { AKEYCODE_NUMPAD_2,        0x62, 0x50 },
        { AKEYCODE_NUMPAD_3,        0x63, 0x51 },
        { AKEYCODE_NUMPAD_4,        0x64, 0x4B },
        { AKEYCODE_NUMPAD_5,        0x65, 0x4C },
        { AKEYCODE_NUMPAD_6,        0x66, 0x4D },
        { AKEYCODE_NUMPAD_7,        0x67, 0x47 },
        { AKEYCODE_NUMPAD_8,        0x68, 0x48 },
        { AKEYCODE_NUMPAD_9,        0x69, 0x49 },
        { AKEYCODE_NUMPAD_DIVIDE,   0x6F, 0xE035 },    // Extended
        { AKEYCODE_NUMPAD_MULTIPLY, 0x6A, 0x37 },
        { AKEYCODE_NUMPAD_SUBTRACT, 0x6D, 0x4A },
        { AKEYCODE_NUMPAD_ADD,      0x6B, 0x4E },
        { AKEYCODE_NUMPAD_DOT,      0x6E, 0x53 },
        { AKEYCODE_NUMPAD_ENTER,    0x0D, 0xE01C },    // Extended
        { AKEYCODE_NUM_LOCK,        0x90, 0x45 },

        // Lock keys
        { AKEYCODE_CAPS_LOCK,   0x14, 0x3A },
        { AKEYCODE_SCROLL_LOCK, 0x91, 0x46 },

        // System keys
        { AKEYCODE_BREAK, 0x13, 0xE046 },      // Pause/Break (extended)
        { AKEYCODE_SYSRQ, 0x2C, 0xE037 },      // Print Screen (extended)

        // End of table marker
        { 0, 0, 0 }
    };

    // -------------------------------------------------------------------------
    // Constructor
    // -------------------------------------------------------------------------
    AndroidKeyboardCapture::AndroidKeyboardCapture(ControllerManagerPtr pControllerManager)
        : KeyboardController(pControllerManager)
    {
    }

    // -------------------------------------------------------------------------
    // ProcessMessage — process AInputEvent from Android input queue
    // AMD filters for AINPUT_SOURCE_KEYBOARD + AINPUT_EVENT_TYPE_KEY,
    // then looks up the mapping and packs VK + scancode + flags
    // -------------------------------------------------------------------------
    bool AndroidKeyboardCapture::ProcessMessage(const AInputEvent* event)
    {
        if (event == nullptr) return false;

        if ((AInputEvent_getSource(event) & AINPUT_SOURCE_KEYBOARD) == 0)
            return false;
        if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_KEY)
            return false;

        int32_t keyCode = AKeyEvent_getKeyCode(event);
        int32_t action = AKeyEvent_getAction(event);

        // Only process key down and key up events
        if (action != AKEY_EVENT_ACTION_DOWN && action != AKEY_EVENT_ACTION_UP)
            return false;

        // Find the mapping for this Android keycode
        int virtualKey = 0;
        int scanCode = 0;

        for (int i = 0; g_KeyTable[i].androidKeyCode != 0; ++i)
        {
            if (g_KeyTable[i].androidKeyCode == keyCode)
            {
                virtualKey = g_KeyTable[i].windowsVirtualKey;
                scanCode = g_KeyTable[i].windowsScanCode;
                break;
            }
        }

        if (virtualKey == 0)
        {
            __android_log_print(ANDROID_LOG_WARN, TRACE_SCOPE,
                "No mapping for Android keycode: %d", keyCode);
            return false;
        }

        // Pack event value: low16=VK, bits16-23=scancode, high32=flags
        int64_t packed = static_cast<int64_t>(virtualKey & 0xFFFF);
        packed |= static_cast<int64_t>((scanCode & 0xFF) << 16);

        // Set key up flag
        if (action == AKEY_EVENT_ACTION_UP)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);

        // Set extended flag if scan code has extended bit (0xE000)
        if (scanCode & 0xE000)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED);

        CtlEvent ev;
        ev.value = packed;
        std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
        if (m_pControllerManager != nullptr)
        {
            m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
        }

        return true;
    }

    // -------------------------------------------------------------------------
    // ProcessKeyEvent — simplified key event handler (for JNI bridge)
    // -------------------------------------------------------------------------
    void AndroidKeyboardCapture::ProcessKeyEvent(int keyCode, int action)
    {
        bool isUp = (action == AKEY_EVENT_ACTION_UP);

        // Find mapping
        int virtualKey = 0;
        int scanCode = 0;
        for (int i = 0; g_KeyTable[i].androidKeyCode != 0; ++i)
        {
            if (g_KeyTable[i].androidKeyCode == keyCode)
            {
                virtualKey = g_KeyTable[i].windowsVirtualKey;
                scanCode = g_KeyTable[i].windowsScanCode;
                break;
            }
        }
        if (virtualKey == 0) return;

        int64_t packed = static_cast<int64_t>(virtualKey & 0xFFFF);
        packed |= static_cast<int64_t>((scanCode & 0xFF) << 16);
        if (isUp)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);
        if (scanCode & 0xE000)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED);

        CtlEvent ev;
        ev.value = packed;
        std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
        if (m_pControllerManager != nullptr)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
    }

    // -------------------------------------------------------------------------
    // ReleaseModifiers — force-release all modifier keys
    // AMD sends key-up events for all common modifiers (Shift, Ctrl, Alt)
    // Called on focus loss to prevent stuck modifier keys
    // -------------------------------------------------------------------------
    void AndroidKeyboardCapture::ReleaseModifiers()
    {
        static const int modifierKeys[] = {
            AKEYCODE_SHIFT_LEFT, AKEYCODE_SHIFT_RIGHT,
            AKEYCODE_CTRL_LEFT,  AKEYCODE_CTRL_RIGHT,
            AKEYCODE_ALT_LEFT,   AKEYCODE_ALT_RIGHT,
            AKEYCODE_META_LEFT,  AKEYCODE_META_RIGHT,
        };

        for (int androidKeyCode : modifierKeys)
        {
            int virtualKey = 0;
            int scanCode = 0;

            for (int i = 0; g_KeyTable[i].androidKeyCode != 0; ++i)
            {
                if (g_KeyTable[i].androidKeyCode == androidKeyCode)
                {
                    virtualKey = g_KeyTable[i].windowsVirtualKey;
                    scanCode = g_KeyTable[i].windowsScanCode;
                    break;
                }
            }

            if (virtualKey != 0)
            {
                int64_t packed = static_cast<int64_t>(virtualKey & 0xFFFF);
                packed |= static_cast<int64_t>((scanCode & 0xFF) << 16);
                packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);
                if (scanCode & 0xE000)
                    packed |= static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED);

                CtlEvent ev;
                ev.value = packed;
                std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
                if (m_pControllerManager != nullptr)
                    m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
            }
        }
    }

} // namespace nsdk::ctls

#endif
