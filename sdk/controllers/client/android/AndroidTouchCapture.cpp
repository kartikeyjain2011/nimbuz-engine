/*
 * NimbusStream SDK — Android Touch Capture Implementation
 * AMD ref: controllers/client/android/TouchControllerAndroid.cpp
 * Namespace: nsdk::ctls
 *
 * Multi-touch capture from Android AInputEvent. Processes AMOTION_EVENT_*
 * actions with multi-pointer support, viewport normalization, and
 * aspect ratio preservation.
 *
 * AMD's TouchControllerAndroid has:
 *   - Constructor: set device ID, description, event IDs
 *   - NormalizeTouchPoint: map raw touch coords to [0,1] using
 *     VideoReceiver display/stream resolution and viewport with
 *     aspect ratio preservation (preserveAspect flag)
 *   - ProcessMessage: full AInputEvent processing:
 *     - Filter: AINPUT_SOURCE_TOUCHSCREEN only (reject mouse-generated touch)
 *     - AMOTION_EVENT_ACTION_DOWN: first pointer down
 *     - AMOTION_EVENT_ACTION_POINTER_DOWN: additional pointer down
 *     - AMOTION_EVENT_ACTION_UP: last pointer up
 *     - AMOTION_EVENT_ACTION_POINTER_UP: one of multiple pointers up
 *     - AMOTION_EVENT_ACTION_MOVE: movement of all active pointers
 *     - Pointer index extraction from action mask for multi-touch
 *     - Active pointer tracking map
 *     - Event time from AMotionEvent_getEventTime (nanoseconds / 100)
 *   - AddTouchPoint: normalize + add to TouchEvent, reject out-of-viewport
 *   - TouchEvent sent as AMF_VARIANT_INTERFACE through transport
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "AndroidTouchCapture.h"
#include "../ControllerManager.h"
#include <android/input.h>
#include <cstring>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Constructor
    // -------------------------------------------------------------------------
    AndroidTouchCapture::AndroidTouchCapture(ControllerManagerPtr pControllerManager,
                                             int32_t viewWidth, int32_t viewHeight)
        : ControllerBase(pControllerManager)
        , m_ViewWidth(viewWidth)
        , m_ViewHeight(viewHeight)
    {
        m_ID = DEVICE_TOUCHSCREEN;
        m_Description = "Android Touch";
    }

    // -------------------------------------------------------------------------
    // NormalizeTouchPoint — map raw touch coords to [0,1]
    // AMD uses VideoReceiver display/stream resolution with viewport
    // and aspect ratio preservation. We use view dimensions directly.
    // -------------------------------------------------------------------------
    AndroidTouchCapture::TouchPoint AndroidTouchCapture::NormalizeTouchPoint(
        const TouchPoint& point, bool preserveAspect) const
    {
        TouchPoint out(point);

        if (m_ViewWidth <= 0 || m_ViewHeight <= 0)
        {
            out.x = -1;
            out.y = -1;
            return out;
        }

        // Check if point is within view bounds
        if (point.x < 0 || point.x > m_ViewWidth || point.y < 0 || point.y > m_ViewHeight)
        {
            out.x = -1;
            out.y = -1;
            return out;
        }

        if (preserveAspect && m_StreamWidth > 0 && m_StreamHeight > 0)
        {
            // Compute viewport with aspect ratio preservation
            float viewAspect = static_cast<float>(m_ViewWidth) / static_cast<float>(m_ViewHeight);
            float streamAspect = static_cast<float>(m_StreamWidth) / static_cast<float>(m_StreamHeight);

            float vpLeft = 0, vpTop = 0, vpWidth = static_cast<float>(m_ViewWidth), vpHeight = static_cast<float>(m_ViewHeight);

            if (streamAspect < viewAspect)
            {
                // Pillarbox
                vpWidth = static_cast<float>(m_ViewHeight) * streamAspect;
                vpLeft = (static_cast<float>(m_ViewWidth) - vpWidth) * 0.5f;
            }
            else if (streamAspect > viewAspect)
            {
                // Letterbox
                vpHeight = static_cast<float>(m_ViewWidth) / streamAspect;
                vpTop = (static_cast<float>(m_ViewHeight) - vpHeight) * 0.5f;
            }

            // Check if point is within active viewport
            if (point.x < vpLeft || point.x > vpLeft + vpWidth ||
                point.y < vpTop || point.y > vpTop + vpHeight)
            {
                out.x = -1;
                out.y = -1;
                return out;
            }

            out.x = (point.x - vpLeft) / vpWidth;
            out.y = (point.y - vpTop) / vpHeight;
        }
        else
        {
            // Simple normalization
            out.x = point.x / static_cast<float>(m_ViewWidth);
            out.y = point.y / static_cast<float>(m_ViewHeight);
        }

        // Clamp to valid range
        if (out.x > 1.0f || out.y > 1.0f)
        {
            out.x = -1;
            out.y = -1;
        }

        return out;
    }

    // -------------------------------------------------------------------------
    // AddTouchPoint — normalize and add to touch event
    // AMD normalizes then adds if valid (not -1)
    // -------------------------------------------------------------------------
    bool AndroidTouchCapture::AddTouchPoint(TouchEvent& touchEvent,
                                             const TouchPoint& point,
                                             bool preserveAspect)
    {
        TouchPoint normalized = NormalizeTouchPoint(point, preserveAspect);
        if (normalized.x < 0 || normalized.y < 0)
            return false;

        touchEvent.AddPointer(normalized.touchId, normalized.x, normalized.y);
        return true;
    }

    // -------------------------------------------------------------------------
    // ProcessMessage — process AInputEvent from Android input queue
    // AMD filters for AINPUT_SOURCE_TOUCHSCREEN only (rejects mouse-generated
    // touch events by checking that no other source bits are set).
    // Handles all AMOTION_EVENT_ACTION_* types with multi-pointer support.
    // -------------------------------------------------------------------------
    bool AndroidTouchCapture::ProcessMessage(const AInputEvent* event)
    {
        if (event == nullptr) return false;

        int32_t type = AInputEvent_getType(event);
        int32_t source = AInputEvent_getSource(event);

        // Only process true touchscreen events — reject mouse-generated touch
        // AMD: (source & TOUCHSCREEN) != 0 && (source & ~TOUCHSCREEN) == 0
        if ((source & AINPUT_SOURCE_TOUCHSCREEN) == 0) return false;
        if ((source & (~AINPUT_SOURCE_TOUCHSCREEN)) != 0) return false;

        if (type != AINPUT_EVENT_TYPE_MOTION) return false;

        // Determine if aspect ratio should be preserved
        bool preserveAspect = (m_StreamWidth > 0 && m_StreamHeight > 0);

        int64_t eventTime = AMotionEvent_getEventTime(event) / 100;
        int32_t action = AMotionEvent_getAction(event);
        int32_t actionMasked = action & AMOTION_EVENT_ACTION_MASK;

        TouchEvent touchEvent(actionMasked, eventTime);
        bool handled = false;

        switch (actionMasked)
        {
        case AMOTION_EVENT_ACTION_DOWN:
        {
            // First pointer down
            int32_t pointerId = AMotionEvent_getPointerId(event, 0);
            float x = AMotionEvent_getX(event, 0);
            float y = AMotionEvent_getY(event, 0);
            m_ActivePointers[pointerId] = true;
            handled = AddTouchPoint(touchEvent, TouchPoint(pointerId, x, y), preserveAspect);
            break;
        }
        case AMOTION_EVENT_ACTION_POINTER_DOWN:
        {
            // Additional pointer down — extract pointer index from action
            size_t pointerIndex = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)
                                  >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
            int32_t pointerId = AMotionEvent_getPointerId(event, pointerIndex);
            float x = AMotionEvent_getX(event, pointerIndex);
            float y = AMotionEvent_getY(event, pointerIndex);
            m_ActivePointers[pointerId] = true;
            handled = AddTouchPoint(touchEvent, TouchPoint(pointerId, x, y), preserveAspect);
            break;
        }
        case AMOTION_EVENT_ACTION_UP:
        {
            // Last pointer up
            int32_t pointerId = AMotionEvent_getPointerId(event, 0);
            float x = AMotionEvent_getX(event, 0);
            float y = AMotionEvent_getY(event, 0);
            m_ActivePointers.erase(pointerId);
            handled = AddTouchPoint(touchEvent, TouchPoint(pointerId, x, y), preserveAspect);
            break;
        }
        case AMOTION_EVENT_ACTION_POINTER_UP:
        {
            // One of multiple pointers up
            size_t pointerIndex = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)
                                  >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
            int32_t pointerId = AMotionEvent_getPointerId(event, pointerIndex);
            float x = AMotionEvent_getX(event, pointerIndex);
            float y = AMotionEvent_getY(event, pointerIndex);
            m_ActivePointers.erase(pointerId);
            handled = AddTouchPoint(touchEvent, TouchPoint(pointerId, x, y), preserveAspect);
            break;
        }
        case AMOTION_EVENT_ACTION_MOVE:
        {
            // Movement of all active pointers
            size_t pointerCount = AMotionEvent_getPointerCount(event);
            for (size_t i = 0; i < pointerCount; ++i)
            {
                int32_t pointerId = AMotionEvent_getPointerId(event, i);
                float x = AMotionEvent_getX(event, i);
                float y = AMotionEvent_getY(event, i);
                if (m_ActivePointers.count(pointerId) != 0)
                {
                    handled = handled || AddTouchPoint(touchEvent, TouchPoint(pointerId, x, y), preserveAspect);
                }
            }
            break;
        }
        default:
            break;
        }

        if (handled)
        {
            // Send through transport
            auto data = touchEvent.Serialize();
            CtlEvent ev;
            ev.value = static_cast<int64_t>(touchEvent.GetPointerCount());
            std::string eventID = std::string(m_ID) + DEVICE_TOUCHSCREEN_TOUCH;
            if (m_pControllerManager != nullptr)
            {
                m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
            }
        }

        return handled;
    }

    // -------------------------------------------------------------------------
    // ProcessTouchEvent — simplified touch handler (for JNI bridge)
    // -------------------------------------------------------------------------
    void AndroidTouchCapture::ProcessTouchEvent(int32_t action, int64_t eventTime,
        int32_t pointerCount, const int32_t* pointerIds,
        const float* xCoords, const float* yCoords)
    {
        if (m_ViewWidth <= 0 || m_ViewHeight <= 0 || pointerCount <= 0) return;

        TouchEvent touchEvent(action, eventTime);
        bool handled = false;

        for (int32_t i = 0; i < pointerCount; ++i)
        {
            float normX = xCoords[i] / static_cast<float>(m_ViewWidth);
            float normY = yCoords[i] / static_cast<float>(m_ViewHeight);

            if (normX >= 0.0f && normX <= 1.0f && normY >= 0.0f && normY <= 1.0f)
            {
                touchEvent.AddPointer(pointerIds[i], normX, normY);
                handled = true;
            }
        }

        if (handled)
        {
            auto data = touchEvent.Serialize();
            CtlEvent ev;
            ev.value = static_cast<int64_t>(pointerCount);
            std::string eventID = std::string(m_ID) + DEVICE_TOUCHSCREEN_TOUCH;
            if (m_pControllerManager != nullptr)
                m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
        }
    }

    // -------------------------------------------------------------------------
    // SetViewDimensions — update view size (e.g., on rotation)
    // -------------------------------------------------------------------------
    void AndroidTouchCapture::SetViewDimensions(int32_t width, int32_t height)
    {
        m_ViewWidth = width;
        m_ViewHeight = height;
    }

    // -------------------------------------------------------------------------
    // SetStreamResolution — for aspect ratio preservation
    // -------------------------------------------------------------------------
    void AndroidTouchCapture::SetStreamResolution(int32_t width, int32_t height)
    {
        m_StreamWidth = width;
        m_StreamHeight = height;
    }

} // namespace nsdk::ctls

#endif // __ANDROID__
