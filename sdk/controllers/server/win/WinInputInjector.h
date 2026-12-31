/*
 * NimbusStream SDK — Windows Input Injector Aggregator (Server)
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../ControllerManagerSvr.h"
#include "WinMouseInjector.h"
#include "WinKeyboardInjector.h"
#include "WinGamepadInjector.h"
#include "WinTouchInjector.h"

namespace nsdk::ctls::svr
{
    class WinInputInjector
    {
    public:
        WinInputInjector(ControllerManager::Ptr pManager);
        ~WinInputInjector();
        void Initialize();
        void Shutdown();

    private:
        ControllerManager::Ptr                      m_pManager;
        std::shared_ptr<WinMouseInjector>           m_pMouse;
        std::shared_ptr<WinKeyboardInjector>        m_pKeyboard;
        std::shared_ptr<WinGamepadInjector>         m_pGamepad;
        std::shared_ptr<WinTouchInjector>           m_pTouch;
    };

} // namespace nsdk::ctls::svr

#endif
