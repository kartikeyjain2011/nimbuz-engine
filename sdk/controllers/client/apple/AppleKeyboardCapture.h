/*
 * NimbusStream SDK — Apple GameController Keyboard Capture (Client)
 * AMD ref: controllers/client/<plat>/KeyboardController<Plat>.h
 * Namespace: nsdk::ctls
 *
 * Captures the hardware keyboard on iOS 14+/iPadOS 14+/tvOS 14+/macOS 11+/
 * visionOS via GCKeyboard + GCKeyboardInput. The key-changed handler reports
 * keys as GCKeyCode values, which are USB HID Usage IDs (Keyboard/Keypad page
 * 0x07). AppleKeyMap converts each to a Windows VK + scancode so keystrokes
 * inject identically to a real Windows keyboard on the server.
 *
 * Sends DEVICE_KEYBOARD_KEYS events (int64: low16=VK, next16=scancode,
 * high32=flags) — the same wire format as WinKeyboardCapture and
 * EvdevKeyboardCapture.
 *
 * Verified against developer.apple.com/documentation/gamecontroller/
 * gckeyboardinput (keyChangedHandler / button(forKeyCode:) / GCKeyCode).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __APPLE__

#include "../KeyboardController.h"
#include <set>

namespace nsdk::ctls
{
    class AppleKeyboardCapture : public KeyboardController
    {
    public:
        explicit AppleKeyboardCapture(ControllerManagerPtr pControllerManager);
        virtual ~AppleKeyboardCapture();

        // Wire the GCKeyboardInput keyChangedHandler. `gcKeyboard` is an
        // unretained (__bridge) GCKeyboard*; AppleInputManager owns lifecycle.
        void AttachKeyboard(void* gcKeyboard);
        void DetachKeyboard();

        void ReleaseModifiers() override;

    private:
        // Called from the keyChangedHandler block (in the .mm).
        void OnKeyChanged(uint16_t hidUsage, bool pressed);
        void SendKey(uint16_t hidUsage, bool pressed);

        void* m_pKeyboard = nullptr;        // unretained GCKeyboard*
        std::set<uint16_t> m_PressedHid;    // currently-held HID usages
        std::recursive_mutex m_Guard;
    };

} // namespace nsdk::ctls

#endif // __APPLE__
