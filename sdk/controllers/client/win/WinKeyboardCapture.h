/*
 * NimbusStream SDK — Windows Keyboard Capture (Client)
 * AMD ref: controllers/client/win/KeyboardControllerWin.h
 * Namespace: nsdk::ctls
 *
 * Captures keyboard input via WM_KEYDOWN/WM_KEYUP messages.
 * Packs VK code, scancode, and flags into int64_t and sends
 * DEVICE_KEYBOARD_KEYS events through the transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../KeyboardController.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace nsdk::ctls
{
    class WinKeyboardCapture : public KeyboardController
    {
    public:
        explicit WinKeyboardCapture(ControllerManagerPtr pControllerManager);
        virtual ~WinKeyboardCapture() = default;

        bool ProcessMessage(UINT msg, WPARAM wParam, LPARAM lParam);
        void ReleaseModifiers() override;

    private:
        void SendKeyEvent(WPARAM vk, LPARAM lParam, bool isUp);
        uint64_t m_ModifierState = 0;
    };

} // namespace nsdk::ctls

#endif // _WIN32
