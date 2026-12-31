/*
 * NimbusStream SDK — Abstract Server Keyboard Controller
 * AMD ref: controllers/server/KeyboardControllerSvr.h (ssdk::ctls::svr::KeyboardController)
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBaseSvr.h"
#include <set>

namespace nsdk::ctls::svr
{
    class KeyboardController : public ControllerBase
    {
    public:
        explicit KeyboardController(ControllerManagerPtr pControllerManager);
        virtual ~KeyboardController();

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::KEYBOARD; }
        void ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event) override;
        void OnConnectionTerminated() override;

    protected:
        virtual void SendKeyboardScanCode(int64_t key) = 0;
        virtual void SendKeyboardCharacter(uint32_t unicodeChar) = 0;

        void InsertKeyboardScanCode(int64_t key);
        void ReleaseKeyboardScanCodes();

    private:
        std::set<int64_t> m_keyDownSet;
    };

} // namespace nsdk::ctls::svr
