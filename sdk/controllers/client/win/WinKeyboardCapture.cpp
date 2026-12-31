/*
 * NimbusStream SDK — Windows Keyboard Capture Implementation
 * AMD ref: controllers/client/win/KeyboardControllerWin.cpp
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinKeyboardCapture.h"
#include "../ControllerManager.h"

namespace nsdk::ctls
{
    WinKeyboardCapture::WinKeyboardCapture(ControllerManagerPtr pControllerManager)
        : KeyboardController(pControllerManager)
    {
    }

    bool WinKeyboardCapture::ProcessMessage(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            SendKeyEvent(wParam, lParam, false);
            return true;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            SendKeyEvent(wParam, lParam, true);
            return true;
        case WM_CHAR:
        {
            CtlEvent ev;
            ev.value = static_cast<int64_t>(wParam);
            std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_CHARACTER;
            if (m_pControllerManager)
                m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
            return true;
        }
        default:
            return false;
        }
    }

    void WinKeyboardCapture::SendKeyEvent(WPARAM vk, LPARAM lParam, bool isUp)
    {
        // Extract scancode from lParam bits 16-23
        UINT scancode = static_cast<UINT>((lParam >> 16) & 0xFF);
        bool extended = (lParam & (1 << 24)) != 0;

        // If scancode is 0, derive from VK
        if (scancode == 0)
        {
            scancode = ::MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
        }

        // Pack: low 16 bits = VK, next 16 bits = scancode, high 32 bits = flags
        int64_t packed = static_cast<int64_t>(vk & 0xFFFF);
        packed |= static_cast<int64_t>(scancode & 0xFFFF) << 16;

        if (isUp)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);
        if (extended)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED);
        if (scancode == 0)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_NO_SCANCODE);

        CtlEvent ev;
        ev.value = packed;
        std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
    }

    void WinKeyboardCapture::ReleaseModifiers()
    {
        // Release common modifier keys that might be stuck
        static const UINT modifiers[] = {
            VK_LSHIFT, VK_RSHIFT, VK_LCONTROL, VK_RCONTROL,
            VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN
        };
        for (UINT vk : modifiers)
        {
            if (::GetAsyncKeyState(vk) & 0x8000)
            {
                UINT sc = ::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
                int64_t packed = static_cast<int64_t>(vk & 0xFFFF);
                packed |= static_cast<int64_t>(sc & 0xFFFF) << 16;
                packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);

                CtlEvent ev;
                ev.value = packed;
                std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
                if (m_pControllerManager)
                    m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
            }
        }
    }

} // namespace nsdk::ctls

#endif // _WIN32
