/*
 * NimbusStream SDK — Linux uinput Touch Injector (Server)
 * AMD ref: controllers/server/lnx/TouchScreenControllerLnxSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * Creates virtual touchscreen. ABS_MT_SLOT multi-touch protocol B injection.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../TouchScreenControllerSvr.h"

namespace nsdk::ctls::svr
{
    class UinputTouchInjector : public TouchScreenController
    {
    public:
        explicit UinputTouchInjector(ControllerManagerPtr pControllerManager);
        virtual ~UinputTouchInjector();

    protected:
        void InjectTouchEvent(const TouchEvent& touchEvent) override;

    private:
        void CreateDevice();
        void DestroyDevice();
        void EmitEvent(uint16_t type, uint16_t code, int32_t value);

        int m_Fd = -1;
        int32_t m_ScreenW = 1920;
        int32_t m_ScreenH = 1080;
    };

} // namespace nsdk::ctls::svr

#endif
