/*
 * NimbusStream SDK — Windows Input Manager (Client)
 * AMD ref: (aggregator, no direct AMD equivalent)
 * Namespace: nsdk::ctls
 *
 * Creates and registers all Windows client input controllers
 * (mouse, keyboard, gamepad, touch) with the ControllerManager.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../ControllerManager.h"
#include "WinMouseCapture.h"
#include "WinKeyboardCapture.h"
#include "WinGamepadCapture.h"
#include "WinTouchCapture.h"

#include <memory>

namespace nsdk::ctls
{
    class WinInputManager
    {
    public:
        WinInputManager(ControllerManager::Ptr pManager, HWND hWnd, bool relativeMouseInput);
        ~WinInputManager();

        void Initialize();
        void Shutdown();

        bool ProcessMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    private:
        ControllerManager::Ptr                  m_pManager;
        HWND                                    m_hWnd;
        bool                                    m_bRelativeMouse;
        std::shared_ptr<WinMouseCapture>        m_pMouse;
        std::shared_ptr<WinKeyboardCapture>     m_pKeyboard;
        std::shared_ptr<WinGamepadCapture>      m_pGamepad;
        std::shared_ptr<WinTouchCapture>        m_pTouch;
    };

} // namespace nsdk::ctls

#endif // _WIN32
