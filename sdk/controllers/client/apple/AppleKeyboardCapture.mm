/*
 * NimbusStream SDK — Apple GameController Keyboard Capture Implementation
 * Namespace: nsdk::ctls
 *
 * Objective-C++ (.mm). Compiled only on Apple platforms.
 *
 * GCKeyboard.coalesced gives the system-merged keyboard; its keyboardInput
 * (GCKeyboardInput) exposes keyChangedHandler(keyboard, key, keyCode, pressed).
 * keyCode is a GCKeyCode whose rawValue is the USB HID usage. We translate via
 * AppleKeyMap and emit DEVICE_KEYBOARD_KEYS, identical to the Win/Linux paths.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __APPLE__

#import <GameController/GameController.h>

#include "AppleKeyboardCapture.h"
#include "AppleKeyMap.h"
#include "../ControllerManager.h"

namespace nsdk::ctls
{
    AppleKeyboardCapture::AppleKeyboardCapture(ControllerManagerPtr pControllerManager)
        : KeyboardController(pControllerManager)
    {
    }

    AppleKeyboardCapture::~AppleKeyboardCapture()
    {
        DetachKeyboard();
    }

    void AppleKeyboardCapture::AttachKeyboard(void* gcKeyboard)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_pKeyboard = gcKeyboard;

        GCKeyboard* keyboard = (__bridge GCKeyboard*)gcKeyboard;
        GCKeyboardInput* input = keyboard.keyboardInput;
        if (input == nil) return;

        __block AppleKeyboardCapture* self = this;
        input.keyChangedHandler =
            ^(GCKeyboardInput* /*kbd*/, GCControllerButtonInput* /*key*/, GCKeyCode keyCode, BOOL pressed) {
                self->OnKeyChanged((uint16_t)keyCode, pressed ? true : false);
            };
    }

    void AppleKeyboardCapture::DetachKeyboard()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_pKeyboard != nullptr)
        {
            GCKeyboard* keyboard = (__bridge GCKeyboard*)m_pKeyboard;
            GCKeyboardInput* input = keyboard.keyboardInput;
            if (input != nil)
                input.keyChangedHandler = nil;
            m_pKeyboard = nullptr;
        }
    }

    void AppleKeyboardCapture::OnKeyChanged(uint16_t hidUsage, bool pressed)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (pressed)
            m_PressedHid.insert(hidUsage);
        else
            m_PressedHid.erase(hidUsage);
        SendKey(hidUsage, pressed);
    }

    void AppleKeyboardCapture::SendKey(uint16_t hidUsage, bool pressed)
    {
        uint16_t winVK = 0, winSC = 0;
        bool extended = false;
        if (!AppleHidToWindows(hidUsage, winVK, winSC, extended))
            return; // unmapped usage (media keys etc.) — ignore

        // Pack: low 16 = VK, next 16 = scancode, high 32 = flags
        int64_t packed = static_cast<int64_t>(winVK & 0xFFFF);
        packed |= static_cast<int64_t>(winSC & 0xFFFF) << 16;
        if (!pressed)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);
        if (extended)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED);

        CtlEvent cev;
        cev.value = packed;
        std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
    }

    // =========================================================================
    // ReleaseModifiers — send key-up for every currently-held key when focus
    // is lost, so the server never gets a stuck key (1:1 with Win/Linux).
    // =========================================================================
    void AppleKeyboardCapture::ReleaseModifiers()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (uint16_t hidUsage : m_PressedHid)
            SendKey(hidUsage, /*pressed*/ false);
        m_PressedHid.clear();
    }

} // namespace nsdk::ctls

#endif // __APPLE__
