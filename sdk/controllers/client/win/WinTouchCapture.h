/*
 * NimbusStream SDK — Windows Touch Capture (Client)
 * AMD ref: controllers/client/win/TouchControllerWin.h
 * Namespace: nsdk::ctls
 *
 * Captures multi-touch input via WM_TOUCH and GetTouchInputInfo.
 * Normalizes touch coordinates and sends TouchEvent through transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../ControllerBase.h"
#include "../TouchEvent.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <map>

namespace nsdk::ctls
{
    class WinTouchCapture : public ControllerBase
    {
    public:
        struct TouchPoint {
            int32_t touchId = 0;
            float x = 0.0f;
            float y = 0.0f;
            TouchPoint() = default;
            TouchPoint(int32_t id, float px, float py) : touchId(id), x(px), y(py) {}
        };

        WinTouchCapture(ControllerManagerPtr pControllerManager, HWND hWnd);
        virtual ~WinTouchCapture();

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::TOUCHSCREEN; }
        void Update() override {}

        bool ProcessMessage(UINT msg, WPARAM wParam, LPARAM lParam);
        void SetStreamResolution(int32_t width, int32_t height);

    private:
        TouchPoint NormalizeTouchPoint(const TouchPoint& point) const;
        bool AddTouchPoint(TouchEvent* touchEvent, const TouchPoint& point);
        void HandleTouchInput(WPARAM wParam, LPARAM lParam);

        HWND                        m_hWnd;
        std::map<int32_t, bool>     m_ActivePointers;
        int32_t                     m_PointerIDBase = 0;
        int32_t                     m_StreamWidth = 0;
        int32_t                     m_StreamHeight = 0;
    };

} // namespace nsdk::ctls

#endif // _WIN32
