/*
 * NimbusStream SDK — Windows Raw Mouse Capture (Client)
 * AMD ref: controllers/client/win/MouseControllerWin.h
 * Namespace: nsdk::ctls
 *
 * Captures mouse input via WM_INPUT (Raw Input API) for low-latency,
 * high-precision relative and absolute mouse movement. Sends
 * DEVICE_MOUSE_POS (Float2D) and button click events through transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../MouseController.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <vector>

namespace nsdk::ctls
{
    class WinMouseCapture : public MouseController
    {
    public:
        WinMouseCapture(ControllerManagerPtr pControllerManager, HWND hWnd, bool useRelativeInput);
        virtual ~WinMouseCapture();

        bool ProcessMessage(UINT msg, WPARAM wParam, LPARAM lParam);
        bool ProcessInputEvent(const char* eventID, const CtlEvent& event) override;

        Float2D GetMousePosition() const override;
        bool    IsButtonDown(int button) const override;

    protected:
        void UpdateFromServer() override;

    private:
        void InitRawInput();
        void UpdateFromInternalInput(LPARAM lParam);
        void HandleRawInput(LPARAM lParam);
        void SendMousePosition(float dx, float dy, bool absolute);
        void SendButtonEvent(const char* eventID, bool down);

        HWND    m_hWnd;
        bool    m_bRelativePos;
        bool    m_bRawInputInitialized = false;
        float   m_LastX = 0.0f;
        float   m_LastY = 0.0f;
        bool    m_ButtonState[5] = {};  // L, R, M, X1, X2
        std::vector<uint8_t> m_RawBuffer;
    };

} // namespace nsdk::ctls

#endif // _WIN32
