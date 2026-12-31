/*
 * NimbusStream SDK — Windows Input Manager Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinInputManager.h"

namespace nsdk::ctls
{
    WinInputManager::WinInputManager(ControllerManager::Ptr pManager, HWND hWnd, bool relativeMouseInput)
        : m_pManager(pManager)
        , m_hWnd(hWnd)
        , m_bRelativeMouse(relativeMouseInput)
    {
    }

    WinInputManager::~WinInputManager()
    {
        Shutdown();
    }

    void WinInputManager::Initialize()
    {
        m_pMouse = std::make_shared<WinMouseCapture>(m_pManager, m_hWnd, m_bRelativeMouse);
        m_pManager->AddController(m_pMouse);

        m_pKeyboard = std::make_shared<WinKeyboardCapture>(m_pManager);
        m_pManager->AddController(m_pKeyboard);

        m_pGamepad = std::make_shared<WinGamepadCapture>(m_pManager, 0);
        m_pManager->AddController(m_pGamepad);

        // Only register touch if the system supports it
        int touchCaps = ::GetSystemMetrics(SM_DIGITIZER);
        if (touchCaps & (NID_INTEGRATED_TOUCH | NID_EXTERNAL_TOUCH))
        {
            m_pTouch = std::make_shared<WinTouchCapture>(m_pManager, m_hWnd);
            m_pManager->AddController(m_pTouch);
        }
    }

    void WinInputManager::Shutdown()
    {
        if (m_pMouse) { m_pManager->RemoveController(m_pMouse); m_pMouse.reset(); }
        if (m_pKeyboard) { m_pManager->RemoveController(m_pKeyboard); m_pKeyboard.reset(); }
        if (m_pGamepad) { m_pManager->RemoveController(m_pGamepad); m_pGamepad.reset(); }
        if (m_pTouch) { m_pManager->RemoveController(m_pTouch); m_pTouch.reset(); }
    }

    bool WinInputManager::ProcessMessage(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (m_pMouse && m_pMouse->ProcessMessage(msg, wParam, lParam)) return true;
        if (m_pKeyboard && m_pKeyboard->ProcessMessage(msg, wParam, lParam)) return true;
        if (m_pTouch && m_pTouch->ProcessMessage(msg, wParam, lParam)) return true;
        return false;
    }

} // namespace nsdk::ctls

#endif // _WIN32
