/*
 * NimbusStream SDK — Apple GameController Mouse Capture (Client)
 * AMD ref: controllers/client/<plat>/MouseController<Plat>.h
 * Namespace: nsdk::ctls
 *
 * Captures a mouse on iOS 14+/iPadOS 14+/tvOS 14+/macOS 11+/visionOS via
 * GCMouse + GCMouseInput. Delivers raw movement deltas (relative mode),
 * button clicks (left/right/middle + auxiliary), and scroll-wheel deltas.
 *
 * Sends DEVICE_MOUSE_POS (Float2D, relative), DEVICE_MOUSE_L/R/M_CLICK (bool),
 * and DEVICE_MOUSE_M_TRACK (int64 wheel, 120 per notch) — identical wire
 * format to WinMouseCapture and EvdevMouseCapture.
 *
 * Verified against developer.apple.com/documentation/gamecontroller/
 * gcmouseinput (mouseMovedHandler / leftButton / rightButton / middleButton /
 * scroll).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __APPLE__

#include "../MouseController.h"

namespace nsdk::ctls
{
    class AppleMouseCapture : public MouseController
    {
    public:
        explicit AppleMouseCapture(ControllerManagerPtr pControllerManager);
        virtual ~AppleMouseCapture();

        // Wire the GCMouseInput handlers. `gcMouse` is an unretained
        // (__bridge) GCMouse*; AppleInputManager owns the lifecycle.
        void AttachMouse(void* gcMouse);
        void DetachMouse();

        Float2D GetMousePosition() const override;
        bool    IsButtonDown(int button) const override;

    protected:
        void UpdateFromServer() override;

    private:
        // Called from the GameController handler blocks (in the .mm).
        void OnMouseMoved(float deltaX, float deltaY);
        void OnButton(int index, const char* subID, bool pressed);
        void OnScroll(float deltaY);

        void* m_pMouse = nullptr;       // unretained GCMouse*
        float m_AbsoluteX = 0.0f;
        float m_AbsoluteY = 0.0f;
        bool  m_ButtonState[5] = {};    // L, R, M, aux1, aux2
    };

} // namespace nsdk::ctls

#endif // __APPLE__
