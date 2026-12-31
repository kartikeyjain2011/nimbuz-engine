/*
 * NimbusStream SDK — Abstract Keyboard Controller Implementation
 * AMD ref: controllers/client/KeyboardController.cpp
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "KeyboardController.h"
#include "ControllerManager.h"

namespace nsdk::ctls
{
    KeyboardController::KeyboardController(ControllerManagerPtr pControllerManager)
        : ControllerBase(pControllerManager)
    {
        m_ID = DEVICE_KEYBOARD;
        m_Description = "PC keyboard";
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_KEYBOARD_KEYS);
    }

    void KeyboardController::Update()
    {
        // Keyboard is event-driven; no polling needed
    }

} // namespace nsdk::ctls
