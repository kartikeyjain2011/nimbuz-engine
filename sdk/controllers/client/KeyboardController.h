/*
 * NimbusStream SDK — Abstract Keyboard Controller (Client)
 * AMD ref: controllers/client/KeyboardController.h (ssdk::ctls::KeyboardController)
 * Namespace: nsdk::ctls
 *
 * Base class for platform-specific keyboard capture controllers.
 * Captures key events and sends them as DEVICE_KEYBOARD_KEYS events
 * with VK code, scancode, and flags packed into an int64_t.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBase.h"

namespace nsdk::ctls
{
    class KeyboardController : public ControllerBase
    {
    protected:
        explicit KeyboardController(ControllerManagerPtr pControllerManager);

    public:
        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::KEYBOARD; }
        void Update() override;
    };

} // namespace nsdk::ctls
