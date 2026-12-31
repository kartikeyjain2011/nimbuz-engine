/*
 * NimbusStream SDK — Apple Input Manager (Client)
 * AMD ref: (aggregator, no direct AMD equivalent — mirrors WinInputManager /
 *           LinuxInputManager)
 * Namespace: nsdk::ctls
 *
 * Discovers and tracks game controllers, keyboard, and mouse on Apple
 * platforms (iOS / iPadOS / tvOS / macOS / visionOS) via the GameController
 * framework, and registers the matching capture objects with the
 * ControllerManager.
 *
 * Uses GCController connect/disconnect notifications (and the GCKeyboard /
 * GCMouse equivalents) for hotplug, exactly the way Apple recommends in
 * "Discovering game controllers". No CoreBluetooth / BLE GATT — controllers
 * are HID devices handled by Apple's stack.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __APPLE__

#include "../ControllerManager.h"
#include "AppleGamepadCapture.h"
#include "AppleKeyboardCapture.h"
#include "AppleMouseCapture.h"

#include <memory>
#include <vector>
#include <mutex>

namespace nsdk::ctls
{
    class AppleInputManager
    {
    public:
        explicit AppleInputManager(ControllerManager::Ptr pManager);
        ~AppleInputManager();

        void Initialize();
        void Shutdown();

        // Called from the GameController NSNotification observer blocks (.mm).
        void OnControllerConnected(void* gcController);
        void OnControllerDisconnected(void* gcController);
        void OnKeyboardConnected(void* gcKeyboard);
        void OnKeyboardDisconnected(void* gcKeyboard);
        void OnMouseConnected(void* gcMouse);
        void OnMouseDisconnected(void* gcMouse);

    private:
        int  AllocateGamepadIndex();          // 0..kMaxGamepads-1, -1 if full
        void ReleaseGamepadIndex(int index);

        static constexpr int kMaxGamepads = 4;

        struct GamepadSlot
        {
            void* controller = nullptr;       // unretained GCController*
            std::shared_ptr<AppleGamepadCapture> capture;
            int   index = -1;
        };

        ControllerManager::Ptr               m_pManager;
        std::vector<GamepadSlot>             m_Gamepads;
        std::shared_ptr<AppleKeyboardCapture> m_pKeyboard;
        std::shared_ptr<AppleMouseCapture>    m_pMouse;
        bool  m_GamepadIndexUsed[kMaxGamepads] = {};

        // Retained NSNotification observer tokens (id), stored opaquely.
        void* m_ObsControllerConnect    = nullptr;
        void* m_ObsControllerDisconnect = nullptr;
        void* m_ObsKeyboardConnect      = nullptr;
        void* m_ObsKeyboardDisconnect   = nullptr;
        void* m_ObsMouseConnect         = nullptr;
        void* m_ObsMouseDisconnect      = nullptr;

        std::recursive_mutex m_Guard;
    };

} // namespace nsdk::ctls

#endif // __APPLE__
