/*
 * NimbusStream SDK — Linux Input Injector Aggregator Implementation
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "LinuxInputInjector.h"

namespace nsdk::ctls::svr
{
    LinuxInputInjector::LinuxInputInjector(ControllerManager::Ptr pManager) : m_pManager(pManager) {}
    LinuxInputInjector::~LinuxInputInjector() { Shutdown(); }

    void LinuxInputInjector::Initialize()
    {
        m_pMouse = std::make_shared<UinputMouseInjector>(m_pManager);
        m_pManager->AddController(m_pMouse);
        m_pKeyboard = std::make_shared<UinputKeyboardInjector>(m_pManager);
        m_pManager->AddController(m_pKeyboard);
        m_pGamepad = std::make_shared<UinputGamepadInjector>(m_pManager, 0);
        m_pManager->AddController(m_pGamepad);
        m_pTouch = std::make_shared<UinputTouchInjector>(m_pManager);
        m_pManager->AddController(m_pTouch);
    }

    void LinuxInputInjector::Shutdown()
    {
        if (m_pMouse) { m_pManager->RemoveController(m_pMouse); m_pMouse.reset(); }
        if (m_pKeyboard) { m_pManager->RemoveController(m_pKeyboard); m_pKeyboard.reset(); }
        if (m_pGamepad) { m_pManager->RemoveController(m_pGamepad); m_pGamepad.reset(); }
        if (m_pTouch) { m_pManager->RemoveController(m_pTouch); m_pTouch.reset(); }
    }

} // namespace nsdk::ctls::svr

#endif
