/*
 * NimbusStream SDK — Android Touch Capture (Client)
 * AMD ref: controllers/client/android/TouchControllerAndroid.h
 * Namespace: nsdk::ctls
 *
 * Processes AInputEvent touch events (AMOTION_EVENT_ACTION_*).
 * Sends TouchEvent with multi-touch pointers through transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include "../ControllerBase.h"
#include "../TouchEvent.h"
#include <android/input.h>

namespace nsdk::ctls
{
    class AndroidTouchCapture : public ControllerBase
    {
    public:
        AndroidTouchCapture(ControllerManagerPtr pControllerManager, int32_t viewWidth, int32_t viewHeight);
        virtual ~AndroidTouchCapture() = default;

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::TOUCHSCREEN; }
        void Update() override {}

        void ProcessTouchEvent(int32_t action, int64_t eventTime, int32_t pointerCount,
                               const int32_t* pointerIds, const float* xCoords, const float* yCoords);

    private:
        int32_t m_ViewWidth;
        int32_t m_ViewHeight;
    };

} // namespace nsdk::ctls

#endif // __ANDROID__
