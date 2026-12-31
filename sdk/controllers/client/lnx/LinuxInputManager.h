/*
 * NimbusStream SDK — Linux Input Manager (Client)
 * AMD ref: (aggregator, no direct AMD equivalent)
 * Namespace: nsdk::ctls
 *
 * Creates evdev controllers and monitors /dev/input for hotplug via inotify.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../ControllerManager.h"
#include "EvdevMouseCapture.h"
#include "EvdevKeyboardCapture.h"
#include "EvdevGamepadCapture.h"
#include "EvdevTouchCapture.h"
#include <thread>
#include <atomic>
#include <vector>
#include <memory>

namespace nsdk::ctls
{
    class LinuxInputManager
    {
    public:
        LinuxInputManager(ControllerManager::Ptr pManager);
        ~LinuxInputManager();

        void Initialize();
        void Shutdown();

    private:
        void ScanInputDevices();
        void HotplugThreadFunc();
        bool IsMouseDevice(const char* path) const;
        bool IsKeyboardDevice(const char* path) const;
        bool IsGamepadDevice(const char* path) const;
        bool IsTouchDevice(const char* path) const;

        ControllerManager::Ptr                              m_pManager;
        std::vector<std::shared_ptr<EvdevMouseCapture>>     m_Mice;
        std::vector<std::shared_ptr<EvdevKeyboardCapture>>  m_Keyboards;
        std::vector<std::shared_ptr<EvdevGamepadCapture>>   m_Gamepads;
        std::vector<std::shared_ptr<EvdevTouchCapture>>     m_TouchDevices;
        std::thread                                         m_HotplugThread;
        std::atomic<bool>                                   m_bRunning{false};
        int                                                 m_InotifyFd = -1;
    };

} // namespace nsdk::ctls

#endif
