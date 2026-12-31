/*
 * NimbusStream SDK — Linux Input Injector Aggregator (Server)
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../ControllerManagerSvr.h"
#include "UinputMouseInjector.h"
#include "UinputKeyboardInjector.h"
#include "UinputGamepadInjector.h"
#include "UinputTouchInjector.h"

namespace nsdk::ctls::svr
{
    class LinuxInputInjector
    {
    public:
        LinuxInputInjector(ControllerManager::Ptr pManager);
        ~LinuxInputInjector();
        void Initialize();
        void Shutdown();

    private:
        ControllerManager::Ptr                          m_pManager;
        std::shared_ptr<UinputMouseInjector>            m_pMouse;
        std::shared_ptr<UinputKeyboardInjector>         m_pKeyboard;
        std::shared_ptr<UinputGamepadInjector>          m_pGamepad;
        std::shared_ptr<UinputTouchInjector>            m_pTouch;
    };

} // namespace nsdk::ctls::svr

#endif
