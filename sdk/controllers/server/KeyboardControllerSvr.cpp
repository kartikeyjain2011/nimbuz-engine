/*
 * NimbusStream SDK — Abstract Server Keyboard Controller Implementation
 * AMD ref: controllers/server/KeyboardControllerSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "KeyboardControllerSvr.h"
#include <cstring>

namespace nsdk::ctls::svr
{
    KeyboardController::KeyboardController(ControllerManagerPtr pControllerManager)
        : ControllerBase(pControllerManager)
    {
        m_ID = DEVICE_KEYBOARD;
    }

    KeyboardController::~KeyboardController()
    {
        // FIX: Do NOT call ReleaseKeyboardScanCodes() here.
        // It calls SendKeyboardScanCode() which is pure virtual.
        // During destruction, the derived class (UinputKeyboardInjector)
        // vtable is already destroyed, so the pure virtual dispatch
        // causes undefined behavior (crash / abort).
        //
        // Derived classes must call ReleaseKeyboardScanCodes() in their
        // own destructor BEFORE the base destructor runs.
        // Just clear the set to avoid leaking state.
        m_keyDownSet.clear();
    }

    void KeyboardController::ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event)
    {
        if (auto* v = std::get_if<int64_t>(&event.value))
        {
            if (std::strcmp(eventID, DEVICE_KEYBOARD_KEYS) == 0)
            {
                SendKeyboardScanCode(*v);
            }
            else if (std::strcmp(eventID, DEVICE_KEYBOARD_CHARACTER) == 0)
            {
                SendKeyboardCharacter(static_cast<uint32_t>(*v));
            }
        }
    }

    void KeyboardController::OnConnectionTerminated()
    {
        // A dropped session never delivers its key-up events.
        ReleaseKeyboardScanCodes();
        ControllerBase::OnConnectionTerminated();
    }

    void KeyboardController::InsertKeyboardScanCode(int64_t key)
    {
        if ((key & static_cast<int64_t>(DEVICE_KEYBOARD_UP)) == 0)
            m_keyDownSet.insert(key | static_cast<int64_t>(DEVICE_KEYBOARD_UP));
        else
            m_keyDownSet.erase(key);
    }

    void KeyboardController::ReleaseKeyboardScanCodes()
    {
        auto codes = m_keyDownSet;
        for (int64_t code : codes)
            SendKeyboardScanCode(code);
        m_keyDownSet.clear();
    }

} // namespace nsdk::ctls::svr
