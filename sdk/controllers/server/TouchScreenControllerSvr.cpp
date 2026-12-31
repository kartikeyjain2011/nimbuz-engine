/*
 * NimbusStream SDK — Abstract Server Touch Screen Controller Implementation
 * AMD ref: controllers/server/TouchScreenControllerSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TouchScreenControllerSvr.h"

namespace nsdk::ctls::svr
{
    TouchScreenController::TouchScreenController(ControllerManagerPtr pControllerManager)
        : ControllerBase(pControllerManager)
    {
        m_ID = DEVICE_TOUCHSCREEN;
    }

    void TouchScreenController::ProcessInputEvent(const char* /*eventID*/, const nsdk::ctls::CtlEvent& /*event*/)
    {
        // Touch events arrive as serialized TouchEvent blobs.
        // The concrete platform implementation deserializes and injects.
    }

} // namespace nsdk::ctls::svr
