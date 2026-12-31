/*
 * NimbusStream SDK — Windows Touch Capture Implementation
 * AMD ref: controllers/client/win/TouchControllerWin.cpp
 * Namespace: nsdk::ctls
 *
 * Multi-touch capture via WM_POINTER* messages (Windows 8+).
 * Normalizes touch coordinates through video presenter coordinate
 * mapping with aspect ratio preservation and letterbox/pillarbox rejection.
 *
 * AMD's TouchControllerWin has:
 *   - Constructor: RegisterPointerInputTarget for PT_TOUCH/PT_PEN,
 *     EnableMouseInPointer(FALSE) to avoid duplicate mouse events
 *   - NormalizeTouchPoint: MapClientToSource via VideoPresenter,
 *     compute active viewport with aspect ratio correction,
 *     reject points in letterbox/pillarbox bars
 *   - AddTouchPoint: normalize + add to TouchEvent with ID offset
 *   - ProcessMessage: handle WM_POINTERDOWN/UP/UPDATE
 *     - WM_POINTERUPDATE: GetPointerFrameInfo for batch processing
 *       of all active pointers in the same frame
 *     - Fallback to single pointer if frame info fails
 *   - Pointer ID base tracking for consistent IDs across sessions
 *   - Active pointer map for tracking which pointers are down
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinTouchCapture.h"
#include "../ControllerManager.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cmath>
#include <cstring>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Constructor — register for pointer input
    // AMD registers for PT_TOUCH and PT_PEN, disables mouse-from-touch
    // -------------------------------------------------------------------------
    WinTouchCapture::WinTouchCapture(ControllerManagerPtr pControllerManager, HWND hWnd)
        : ControllerBase(pControllerManager)
        , m_hWnd(hWnd)
    {
        m_ID = DEVICE_TOUCHSCREEN;
        m_Description = "Windows Touch";

        if (m_hWnd != nullptr)
        {
            // Register for pointer messages (Windows 8+)
            ::RegisterPointerInputTarget(m_hWnd, PT_TOUCH);
            ::RegisterPointerInputTarget(m_hWnd, PT_PEN);

            // Prevent Windows from generating duplicate mouse events from touch
            ::EnableMouseInPointer(FALSE);
        }
    }

    WinTouchCapture::~WinTouchCapture()
    {
        // Unregister pointer input targets
        if (m_hWnd != nullptr)
        {
            ::RegisterPointerInputTarget(m_hWnd, PT_TOUCH);
        }
    }

    // -------------------------------------------------------------------------
    // NormalizeTouchPoint — map client coords to normalized [0,1] space
    // AMD maps through VideoPresenter::MapClientToSource, then computes
    // active viewport with aspect ratio correction to reject letterbox bars
    // -------------------------------------------------------------------------
    WinTouchCapture::TouchPoint WinTouchCapture::NormalizeTouchPoint(const TouchPoint& point) const
    {
        TouchPoint out(point);

        if (m_hWnd == nullptr)
        {
            out.x = -1.f;
            out.y = -1.f;
            return out;
        }

        // Get client area dimensions
        RECT clientRect = {};
        ::GetClientRect(m_hWnd, &clientRect);
        int clientW = clientRect.right - clientRect.left;
        int clientH = clientRect.bottom - clientRect.top;

        if (clientW <= 0 || clientH <= 0)
        {
            out.x = -1.f;
            out.y = -1.f;
            return out;
        }

        // Validate point is within client area
        if (point.x < 0 || point.x >= clientW || point.y < 0 || point.y >= clientH)
        {
            out.x = -1.f;
            out.y = -1.f;
            return out;
        }

        // If we have stream resolution info, compute active viewport with aspect ratio
        if (m_StreamWidth > 0 && m_StreamHeight > 0)
        {
            float clientAspect = static_cast<float>(clientW) / static_cast<float>(clientH);
            float streamAspect = static_cast<float>(m_StreamWidth) / static_cast<float>(m_StreamHeight);

            // Compute active viewport (where the stream image is rendered)
            int activeLeft = 0, activeTop = 0, activeRight = clientW, activeBottom = clientH;

            if (std::fabs(clientAspect - streamAspect) > 1e-6f)
            {
                if (streamAspect < clientAspect)
                {
                    // Pillarbox: black bars on sides
                    float viewportW = static_cast<float>(clientH) * streamAspect;
                    activeLeft = static_cast<int>((clientW - viewportW) * 0.5f + 0.5f);
                    activeRight = activeLeft + static_cast<int>(viewportW + 0.5f);
                }
                else
                {
                    // Letterbox: black bars top/bottom
                    float viewportH = static_cast<float>(clientW) / streamAspect;
                    activeTop = static_cast<int>((clientH - viewportH) * 0.5f + 0.5f);
                    activeBottom = activeTop + static_cast<int>(viewportH + 0.5f);
                }
            }

            // Reject points in letterbox/pillarbox bars
            int px = static_cast<int>(point.x);
            int py = static_cast<int>(point.y);
            if (px < activeLeft || px >= activeRight || py < activeTop || py >= activeBottom)
            {
                out.x = -1.f;
                out.y = -1.f;
                return out;
            }

            // Normalize within active viewport
            float denomX = static_cast<float>(activeRight - activeLeft - 1);
            float denomY = static_cast<float>(activeBottom - activeTop - 1);
            if (denomX <= 0.f || denomY <= 0.f)
            {
                out.x = -1.f;
                out.y = -1.f;
                return out;
            }

            out.x = static_cast<float>(px - activeLeft) / denomX;
            out.y = static_cast<float>(py - activeTop) / denomY;
        }
        else
        {
            // Simple normalization against client area
            out.x = point.x / static_cast<float>(clientW - 1);
            out.y = point.y / static_cast<float>(clientH - 1);
        }

        return out;
    }

    // -------------------------------------------------------------------------
    // AddTouchPoint — normalize and add to touch event
    // AMD subtracts m_PointerIDBase for consistent IDs
    // -------------------------------------------------------------------------
    bool WinTouchCapture::AddTouchPoint(TouchEvent* touchEvent, const TouchPoint& point)
    {
        if (touchEvent == nullptr) return false;

        TouchPoint normalized = NormalizeTouchPoint(point);
        if (normalized.x < 0.f || normalized.y < 0.f) return false;

        touchEvent->AddPointer(
            normalized.touchId - m_PointerIDBase,
            normalized.x,
            normalized.y
        );
        return true;
    }

    // -------------------------------------------------------------------------
    // ProcessMessage — handle WM_POINTER* messages
    // AMD handles:
    //   - WM_POINTERDOWN: add pointer, set action POINTER_DOWN
    //   - WM_POINTERUP: remove pointer, set action POINTER_UP
    //   - WM_POINTERUPDATE: batch process all pointers via GetPointerFrameInfo
    //     with fallback to single pointer
    // -------------------------------------------------------------------------
    bool WinTouchCapture::ProcessMessage(UINT msg, WPARAM wParam, LPARAM /*lParam*/)
    {
        if (msg != WM_POINTERDOWN && msg != WM_POINTERUP && msg != WM_POINTERUPDATE)
            return false;

        const UINT32 pointerId = GET_POINTERID_WPARAM(wParam);

        // Verify this is a touch event (not pen or mouse)
        POINTER_INPUT_TYPE pointerType = PT_POINTER;
        if (!::GetPointerType(pointerId, &pointerType) || pointerType != PT_TOUCH)
            return false;

        // Get pointer info
        POINTER_INFO pi = {};
        if (!::GetPointerInfo(pointerId, &pi))
            return false;

        // Track pointer ID base for consistent IDs
        if (m_ActivePointers.empty())
            m_PointerIDBase = pointerId;

        // Convert screen coords to client coords
        POINT ptClient = pi.ptPixelLocation;
        ::ScreenToClient(m_hWnd, &ptClient);

        // Determine action
        int32_t action = 0;
        switch (msg)
        {
        case WM_POINTERDOWN:
            action = TOUCH_EVENT_ACTION_POINTER_DOWN;
            m_ActivePointers[static_cast<int32_t>(pointerId)] = true;
            break;
        case WM_POINTERUP:
            action = TOUCH_EVENT_ACTION_POINTER_UP;
            m_ActivePointers.erase(static_cast<int32_t>(pointerId));
            break;
        case WM_POINTERUPDATE:
            action = TOUCH_EVENT_ACTION_MOVE;
            break;
        default:
            return false;
        }

        // Create touch event
        int64_t eventTime = static_cast<int64_t>(::GetMessageTime());
        TouchEvent touchEvent(action, eventTime);
        bool handled = false;

        if (msg == WM_POINTERUPDATE)
        {
            // Batch process: get all pointers in the same frame
            UINT32 frameCount = 0;
            if (::GetPointerFrameInfo(pointerId, &frameCount, nullptr) && frameCount > 0)
            {
                std::vector<POINTER_INFO> frame(frameCount);
                if (::GetPointerFrameInfo(pointerId, &frameCount, frame.data()))
                {
                    for (UINT32 i = 0; i < frameCount; ++i)
                    {
                        POINTER_INPUT_TYPE t = PT_POINTER;
                        if (!::GetPointerType(frame[i].pointerId, &t) || t != PT_TOUCH)
                            continue;
                        if (m_ActivePointers.count(static_cast<int32_t>(frame[i].pointerId)) == 0)
                            continue;

                        POINT pt = frame[i].ptPixelLocation;
                        ::ScreenToClient(m_hWnd, &pt);
                        handled = handled || AddTouchPoint(&touchEvent,
                            TouchPoint(static_cast<int32_t>(frame[i].pointerId),
                                       static_cast<float>(pt.x), static_cast<float>(pt.y)));
                    }
                }
            }

            // Fallback to single pointer if frame processing failed
            if (!handled && m_ActivePointers.count(static_cast<int32_t>(pointerId)) != 0)
            {
                handled = AddTouchPoint(&touchEvent,
                    TouchPoint(static_cast<int32_t>(pointerId),
                               static_cast<float>(ptClient.x), static_cast<float>(ptClient.y)));
            }
        }
        else
        {
            // Single pointer event (down or up)
            handled = AddTouchPoint(&touchEvent,
                TouchPoint(static_cast<int32_t>(pointerId),
                           static_cast<float>(ptClient.x), static_cast<float>(ptClient.y)));
        }

        if (!handled) return false;

        // Send through transport
        auto data = touchEvent.Serialize();
        CtlEvent ev;
        ev.value = static_cast<int64_t>(touchEvent.GetPointerCount());
        std::string eventID = std::string(m_ID) + DEVICE_TOUCHSCREEN_TOUCH;
        if (m_pControllerManager != nullptr)
        {
            m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
        }

        return true;
    }

    // -------------------------------------------------------------------------
    // SetStreamResolution — for aspect ratio correction in normalization
    // -------------------------------------------------------------------------
    void WinTouchCapture::SetStreamResolution(int32_t width, int32_t height)
    {
        m_StreamWidth = width;
        m_StreamHeight = height;
    }

} // namespace nsdk::ctls

#endif // _WIN32
