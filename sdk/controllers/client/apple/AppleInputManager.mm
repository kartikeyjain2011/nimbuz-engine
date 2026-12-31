/*
 * NimbusStream SDK — Apple Input Manager Implementation
 * Namespace: nsdk::ctls
 *
 * Objective-C++ (.mm). Compiled only on Apple platforms.
 *
 * Discovery follows Apple's "Discovering game controllers":
 *   - Observe GCControllerDidConnect/DidDisconnect (gamepads)
 *   - Observe GCKeyboardDidConnect/DidDisconnect (hardware keyboard)
 *   - Observe GCMouseDidConnect/DidDisconnect (mouse)
 *   - Enumerate already-connected devices at startup ([GCController controllers],
 *     [GCKeyboard coalescedKeyboard], [GCMouse current])
 *   - Call [GCController startWirelessControllerDiscoveryWithCompletionHandler:]
 *     to pick up paired Bluetooth pads that haven't announced yet.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __APPLE__

#import <Foundation/Foundation.h>
#import <GameController/GameController.h>

#include "AppleInputManager.h"

namespace nsdk::ctls
{
    AppleInputManager::AppleInputManager(ControllerManager::Ptr pManager)
        : m_pManager(std::move(pManager))
    {
    }

    AppleInputManager::~AppleInputManager()
    {
        Shutdown();
    }

    int AppleInputManager::AllocateGamepadIndex()
    {
        for (int i = 0; i < kMaxGamepads; ++i)
        {
            if (!m_GamepadIndexUsed[i])
            {
                m_GamepadIndexUsed[i] = true;
                return i;
            }
        }
        return -1;
    }

    void AppleInputManager::ReleaseGamepadIndex(int index)
    {
        if (index >= 0 && index < kMaxGamepads)
            m_GamepadIndexUsed[index] = false;
    }

    void AppleInputManager::Initialize()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
        AppleInputManager* self = this;

        // ---- Controller (gamepad) hotplug ----
        m_ObsControllerConnect = (__bridge_retained void*)
            [nc addObserverForName:GCControllerDidConnectNotification object:nil queue:nil
                        usingBlock:^(NSNotification* note) {
                            self->OnControllerConnected((__bridge void*)note.object);
                        }];
        m_ObsControllerDisconnect = (__bridge_retained void*)
            [nc addObserverForName:GCControllerDidDisconnectNotification object:nil queue:nil
                        usingBlock:^(NSNotification* note) {
                            self->OnControllerDisconnected((__bridge void*)note.object);
                        }];

        // ---- Keyboard hotplug (iOS/tvOS/macOS 14+) ----
        if (@available(iOS 14.0, tvOS 14.0, macOS 11.0, *))
        {
            m_ObsKeyboardConnect = (__bridge_retained void*)
                [nc addObserverForName:GCKeyboardDidConnectNotification object:nil queue:nil
                            usingBlock:^(NSNotification* note) {
                                self->OnKeyboardConnected((__bridge void*)note.object);
                            }];
            m_ObsKeyboardDisconnect = (__bridge_retained void*)
                [nc addObserverForName:GCKeyboardDidDisconnectNotification object:nil queue:nil
                            usingBlock:^(NSNotification* note) {
                                self->OnKeyboardDisconnected((__bridge void*)note.object);
                            }];

            // ---- Mouse hotplug ----
            m_ObsMouseConnect = (__bridge_retained void*)
                [nc addObserverForName:GCMouseDidConnectNotification object:nil queue:nil
                            usingBlock:^(NSNotification* note) {
                                self->OnMouseConnected((__bridge void*)note.object);
                            }];
            m_ObsMouseDisconnect = (__bridge_retained void*)
                [nc addObserverForName:GCMouseDidDisconnectNotification object:nil queue:nil
                            usingBlock:^(NSNotification* note) {
                                self->OnMouseDisconnected((__bridge void*)note.object);
                            }];
        }

        // ---- Enumerate already-connected devices ----
        for (GCController* c in [GCController controllers])
            OnControllerConnected((__bridge void*)c);

        if (@available(iOS 14.0, tvOS 14.0, macOS 11.0, *))
        {
            GCKeyboard* kbd = [GCKeyboard coalescedKeyboard];
            if (kbd != nil) OnKeyboardConnected((__bridge void*)kbd);

            GCMouse* mouse = [GCMouse current];
            if (mouse != nil) OnMouseConnected((__bridge void*)mouse);
        }

        // Pick up paired-but-silent Bluetooth controllers.
        [GCController startWirelessControllerDiscoveryWithCompletionHandler:^{ }];
    }

    void AppleInputManager::Shutdown()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
        auto removeObs = [&](void*& token) {
            if (token != nullptr)
            {
                id obs = (__bridge_transfer id)token; // transfer ownership back to ARC
                [nc removeObserver:obs];
                token = nullptr;
            }
        };
        removeObs(m_ObsControllerConnect);
        removeObs(m_ObsControllerDisconnect);
        removeObs(m_ObsKeyboardConnect);
        removeObs(m_ObsKeyboardDisconnect);
        removeObs(m_ObsMouseConnect);
        removeObs(m_ObsMouseDisconnect);

        for (auto& slot : m_Gamepads)
        {
            if (slot.capture)
            {
                slot.capture->OnConnectionTerminated();
                slot.capture->DetachController();
                if (m_pManager) m_pManager->RemoveController(slot.capture);
            }
        }
        m_Gamepads.clear();
        for (int i = 0; i < kMaxGamepads; ++i) m_GamepadIndexUsed[i] = false;

        if (m_pKeyboard)
        {
            m_pKeyboard->DetachKeyboard();
            if (m_pManager) m_pManager->RemoveController(m_pKeyboard);
            m_pKeyboard.reset();
        }
        if (m_pMouse)
        {
            m_pMouse->DetachMouse();
            m_pMouse->OnConnectionTerminated();
            if (m_pManager) m_pManager->RemoveController(m_pMouse);
            m_pMouse.reset();
        }
    }

    // =========================================================================
    // Gamepad connect/disconnect
    // =========================================================================
    void AppleInputManager::OnControllerConnected(void* gcController)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (gcController == nullptr) return;

        GCController* controller = (__bridge GCController*)gcController;
        if (controller.extendedGamepad == nil) return; // need the extended profile

        // Ignore if we already track this controller.
        for (const auto& slot : m_Gamepads)
            if (slot.controller == gcController) return;

        int index = AllocateGamepadIndex();
        if (index < 0) return; // already at kMaxGamepads

        controller.playerIndex = (GCControllerPlayerIndex)index;

        auto capture = std::make_shared<AppleGamepadCapture>(m_pManager, index);
        capture->AttachController(gcController);
        if (m_pManager) m_pManager->AddController(capture);
        capture->OnConnectionEstablished();

        GamepadSlot slot;
        slot.controller = gcController;
        slot.capture = capture;
        slot.index = index;
        m_Gamepads.push_back(std::move(slot));
    }

    void AppleInputManager::OnControllerDisconnected(void* gcController)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (auto it = m_Gamepads.begin(); it != m_Gamepads.end(); ++it)
        {
            if (it->controller == gcController)
            {
                if (it->capture)
                {
                    it->capture->OnConnectionTerminated();
                    it->capture->DetachController();
                    if (m_pManager) m_pManager->RemoveController(it->capture);
                }
                ReleaseGamepadIndex(it->index);
                m_Gamepads.erase(it);
                return;
            }
        }
    }

    // =========================================================================
    // Keyboard connect/disconnect (single coalesced keyboard)
    // =========================================================================
    void AppleInputManager::OnKeyboardConnected(void* gcKeyboard)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (gcKeyboard == nullptr || m_pKeyboard) return;

        m_pKeyboard = std::make_shared<AppleKeyboardCapture>(m_pManager);
        m_pKeyboard->AttachKeyboard(gcKeyboard);
        if (m_pManager) m_pManager->AddController(m_pKeyboard);
        m_pKeyboard->OnConnectionEstablished();
    }

    void AppleInputManager::OnKeyboardDisconnected(void* /*gcKeyboard*/)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (!m_pKeyboard) return;
        m_pKeyboard->ReleaseModifiers();
        m_pKeyboard->DetachKeyboard();
        m_pKeyboard->OnConnectionTerminated();
        if (m_pManager) m_pManager->RemoveController(m_pKeyboard);
        m_pKeyboard.reset();
    }

    // =========================================================================
    // Mouse connect/disconnect
    // =========================================================================
    void AppleInputManager::OnMouseConnected(void* gcMouse)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (gcMouse == nullptr || m_pMouse) return;

        m_pMouse = std::make_shared<AppleMouseCapture>(m_pManager);
        m_pMouse->AttachMouse(gcMouse);
        if (m_pManager) m_pManager->AddController(m_pMouse);
        m_pMouse->OnConnectionEstablished();
    }

    void AppleInputManager::OnMouseDisconnected(void* /*gcMouse*/)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (!m_pMouse) return;
        m_pMouse->DetachMouse();
        m_pMouse->OnConnectionTerminated();
        if (m_pManager) m_pManager->RemoveController(m_pMouse);
        m_pMouse.reset();
    }

} // namespace nsdk::ctls

#endif // __APPLE__
