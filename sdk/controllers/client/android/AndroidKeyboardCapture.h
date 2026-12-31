/*
 * NimbusStream SDK — Android Keyboard Capture (Client)
 * AMD ref: controllers/client/android/KeyboardControllerAndroid.h
 * Namespace: nsdk::ctls
 *
 * Processes AKEY_EVENT_ACTION_DOWN/UP events from Android NDK.
 * Sends DEVICE_KEYBOARD_KEYS through transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include "../KeyboardController.h"
#include <android/input.h>

namespace nsdk::ctls
{
    class AndroidKeyboardCapture : public KeyboardController
    {
    public:
        explicit AndroidKeyboardCapture(ControllerManagerPtr pControllerManager);
        virtual ~AndroidKeyboardCapture() = default;

        void ProcessKeyEvent(int keyCode, int action);
    };

} // namespace nsdk::ctls

#endif
