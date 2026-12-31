/*
 * NimbusStream SDK — Apple GameController Mouse Capture Implementation
 * Namespace: nsdk::ctls
 *
 * Objective-C++ (.mm). Compiled only on Apple platforms.
 *
 * GCMouse.current gives the active mouse; its mouseInput (GCMouseInput) exposes
 *   mouseMovedHandler(mouse, deltaX, deltaY)
 *   leftButton / rightButton / middleButton / auxiliaryButtons (pressedChanged)
 *   scroll (GCDeviceCursor: .xAxis / .yAxis)
 *
 * Movement: Apple reports deltas with +Y UP (its direction-pad convention).
 * The NimbusStream server cursor uses screen space (+Y DOWN), matching the
 * Windows raw-input and Linux evdev paths, so we negate deltaY. Deltas are
 * normalised by a 1920x1080 reference (same as EvdevMouseCapture) and sent as
 * a relative DEVICE_MOUSE_POS (flags = 0).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __APPLE__

#import <GameController/GameController.h>

#include "AppleMouseCapture.h"
#include "../ControllerManager.h"

namespace nsdk::ctls
{
    AppleMouseCapture::AppleMouseCapture(ControllerManagerPtr pControllerManager)
        : MouseController(pControllerManager)
    {
    }

    AppleMouseCapture::~AppleMouseCapture()
    {
        DetachMouse();
    }

    void AppleMouseCapture::AttachMouse(void* gcMouse)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Sect);
        m_pMouse = gcMouse;

        GCMouse* mouse = (__bridge GCMouse*)gcMouse;
        GCMouseInput* input = mouse.mouseInput;
        if (input == nil) return;

        __block AppleMouseCapture* self = this;

        // ---- Movement deltas ----
        input.mouseMovedHandler = ^(GCMouseInput* /*m*/, float deltaX, float deltaY) {
            self->OnMouseMoved(deltaX, deltaY);
        };

        // ---- Buttons ----
        input.leftButton.pressedChangedHandler =
            ^(GCControllerButtonInput* /*b*/, float /*v*/, BOOL pressed) {
                self->OnButton(0, DEVICE_MOUSE_L_CLICK, pressed ? true : false);
            };
        if (input.rightButton != nil)
        {
            input.rightButton.pressedChangedHandler =
                ^(GCControllerButtonInput* /*b*/, float /*v*/, BOOL pressed) {
                    self->OnButton(1, DEVICE_MOUSE_R_CLICK, pressed ? true : false);
                };
        }
        if (input.middleButton != nil)
        {
            input.middleButton.pressedChangedHandler =
                ^(GCControllerButtonInput* /*b*/, float /*v*/, BOOL pressed) {
                    self->OnButton(2, DEVICE_MOUSE_M_CLICK, pressed ? true : false);
                };
        }

        // ---- Scroll wheel (vertical) ----
        input.scroll.yAxis.valueChangedHandler =
            ^(GCControllerAxisInput* /*axis*/, float value) {
                self->OnScroll(value);
            };
    }

    void AppleMouseCapture::DetachMouse()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Sect);
        if (m_pMouse != nullptr)
        {
            GCMouse* mouse = (__bridge GCMouse*)m_pMouse;
            GCMouseInput* input = mouse.mouseInput;
            if (input != nil)
            {
                input.mouseMovedHandler = nil;
                input.leftButton.pressedChangedHandler = nil;
                if (input.rightButton != nil)  input.rightButton.pressedChangedHandler = nil;
                if (input.middleButton != nil) input.middleButton.pressedChangedHandler = nil;
                input.scroll.yAxis.valueChangedHandler = nil;
            }
            m_pMouse = nullptr;
        }
    }

    void AppleMouseCapture::OnMouseMoved(float deltaX, float deltaY)
    {
        // Apple delta is +Y up; screen space is +Y down -> negate Y.
        float dx = deltaX;
        float dy = -deltaY;
        if (dx == 0.0f && dy == 0.0f) return;

        // Normalise by 1920x1080 reference (1:1 with EvdevMouseCapture).
        float normX = dx / 1920.0f;
        float normY = dy / 1080.0f;

        CtlEvent cev;
        cev.value = Float2D{ normX, normY };
        cev.flags = 0; // relative mode

        {
            std::lock_guard<std::recursive_mutex> lock(m_Sect);
            m_AbsoluteX += dx;
            m_AbsoluteY += dy;
            m_LastMousePoint.x = static_cast<int32_t>(m_AbsoluteX);
            m_LastMousePoint.y = static_cast<int32_t>(m_AbsoluteY);
        }

        std::string eventID = std::string(m_ID) + DEVICE_MOUSE_POS;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
    }

    void AppleMouseCapture::OnButton(int index, const char* subID, bool pressed)
    {
        if (index >= 0 && index < 5)
        {
            std::lock_guard<std::recursive_mutex> lock(m_Sect);
            m_ButtonState[index] = pressed;
        }

        CtlEvent cev;
        cev.value = pressed;
        std::string eventID = std::string(m_ID) + subID;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
    }

    void AppleMouseCapture::OnScroll(float deltaY)
    {
        if (deltaY == 0.0f) return;
        // Windows wheel delta convention: 120 units per notch.
        CtlEvent cev;
        cev.value = static_cast<int64_t>(deltaY * 120.0f);
        std::string eventID = std::string(m_ID) + DEVICE_MOUSE_M_TRACK;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
    }

    Float2D AppleMouseCapture::GetMousePosition() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Sect);
        return { m_AbsoluteX, m_AbsoluteY };
    }

    bool AppleMouseCapture::IsButtonDown(int button) const
    {
        if (button >= 0 && button < 5) return m_ButtonState[button];
        return false;
    }

    void AppleMouseCapture::UpdateFromServer()
    {
        // Server cursor position is rendered by the video/cursor overlay on the
        // Apple client, not by warping a physical cursor (same as Linux).
    }

} // namespace nsdk::ctls

#endif // __APPLE__
