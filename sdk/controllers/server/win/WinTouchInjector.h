/*
 * NimbusStream SDK — Windows Touch Injection (Server)
 * AMD ref: controllers/server/win/TouchScreenControllerWinSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * Uses InitializeTouchInjection and InjectTouchInput with POINTER_TOUCH_INFO.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../TouchScreenControllerSvr.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <vector>

namespace nsdk::ctls::svr
{
    class WinTouchInjector : public TouchScreenController
    {
    public:
        explicit WinTouchInjector(ControllerManagerPtr pControllerManager);
        virtual ~WinTouchInjector() = default;

    protected:
        void InjectTouchEvent(const TouchEvent& touchEvent) override;

    private:
        // POINTER_TOUCH_INFO factories (AMD: DefaultPointerTouchInfo / DefaultPointerInfo)
        POINTER_TOUCH_INFO DefaultPointerTouchInfo() const;
        POINTER_INFO       DefaultPointerInfo() const;

        // Active touch tracking (AMD: UpdateTouch / RemoveTouch over m_Touches)
        void UpdateTouch(const POINTER_TOUCH_INFO& touchInfo);
        void RemoveTouch(UINT32 pointerId);

        // Multi-monitor / DPI-aware geometry (AMD: GetScreenSize / GetMousePosition)
        Size GetScreenSize() const;
        bool GetMousePosition(Point& pos) const;

    private:
        bool                            m_bInitialized = false;
        Size                            m_ScreenSize{0, 0};
        std::vector<POINTER_TOUCH_INFO> m_Touches;
    };

} // namespace nsdk::ctls::svr

#endif
