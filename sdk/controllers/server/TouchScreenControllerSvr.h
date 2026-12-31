/*
 * NimbusStream SDK — Abstract Server Touch Screen Controller
 * AMD ref: controllers/server/TouchScreenControllerSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBaseSvr.h"
#include "../TouchEvent.h"

namespace nsdk::ctls::svr
{
    class TouchScreenController : public ControllerBase
    {
    public:
        explicit TouchScreenController(ControllerManagerPtr pControllerManager);
        virtual ~TouchScreenController() = default;

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::TOUCHSCREEN; }
        void ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event) override;

    protected:
        virtual void InjectTouchEvent(const TouchEvent& touchEvent) = 0;
    };

} // namespace nsdk::ctls::svr
