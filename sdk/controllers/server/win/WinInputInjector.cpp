/*
 * NimbusStream SDK — Windows Input Injector Aggregator Implementation
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinInputInjector.h"

namespace nsdk::ctls::svr
{
    WinInputInjector::WinInputInjector(ControllerManager::Ptr pManager) : m_pManager(pManager) {}
    WinInputInjector::~WinInputInjector() { Shutdown(); }

    void WinInputInjector::Initialize()
    {
        m_pMouse = std::make_shared<WinMouseInjector>(m_pManager);
        m_pManager->AddController(m_pMouse);

        m_pKeyboard = std::make_shared<WinKeyboardInjector>(m_pManager);
        m_pManager->AddController(m_pKeyboard);

        m_pGamepad = std::make_shared<WinGamepadInjector>(m_pManager, 0);
        m_pManager->AddController(m_pGamepad);

        m_pTouch = std::make_shared<WinTouchInjector>(m_pManager);
        m_pManager->AddController(m_pTouch);
    }

    void WinInputInjector::Shutdown()
    {
        if (m_pMouse) { m_pManager->RemoveController(m_pMouse); m_pMouse.reset(); }
        if (m_pKeyboard) { m_pManager->RemoveController(m_pKeyboard); m_pKeyboard.reset(); }
        if (m_pGamepad) { m_pManager->RemoveController(m_pGamepad); m_pGamepad.reset(); }
        if (m_pTouch) { m_pManager->RemoveController(m_pTouch); m_pTouch.reset(); }
    }

} // namespace nsdk::ctls::svr

#endif
