/*
 * NimbusStream SDK — Windows Touch Injection Implementation
 * AMD ref: controllers/server/win/TouchScreenControllerWinSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Server-side touch injection using Windows Touch Injection API.
 * Receives touch events from client transport and injects them
 * into the host OS via InjectTouchInput.
 *
 * AMD's TouchScreenControllerWinSvr has:
 *   - Constructor: InitializeTouchInjection(MAX_TOUCH_COUNT, TOUCH_FEEDBACK_NONE)
 *   - ProcessInputEvent: full touch event processing:
 *     - Extract action and pointer index from action mask
 *     - Build POINTER_TOUCH_INFO for each pointer with:
 *       - pointerType = PT_TOUCH
 *       - pointerId from touch event
 *       - ptPixelLocation scaled to screen resolution
 *       - rcContact area (±2 pixels around contact point)
 *       - touchMask = CONTACTAREA | ORIENTATION | PRESSURE
 *       - orientation = 90, pressure = 512
 *       - pointerFlags: TOUCH_BEGIN, TOUCH_MOVE, TOUCH_END
 *     - UpdateTouch: update existing pointer or add new one
 *       (existing pointers get TOUCH_MOVE flag)
 *     - Sort touches by pointer ID (descending)
 *     - InjectTouchInput with all active touches
 *     - RemoveTouch on pointer up
 *   - DefaultPointerTouchInfo / DefaultPointerInfo: factory methods
 *   - GetScreenSize: multi-monitor aware (MonitorFromPoint)
 *   - GetMousePosition: GetPhysicalCursorPos for DPI-aware position
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinTouchInjector.h"
#include <algorithm>
#include <cstring>

namespace nsdk::ctls::svr
{
    // AMD 1:1 (TouchScreenControllerWinSvr.cpp): InitializeTouchInjection is
    // called with the Windows SDK macro MAX_TOUCH_COUNT (256, defined in
    // <winuser.h>) — the documented maximum number of simultaneous contacts
    // (learn.microsoft.com InitializeTouchInjection: "maxCount ... less than or
    // equal to MAX_TOUCH_COUNT (256)"). We use that SDK macro directly, exactly
    // as AMD does, rather than redefining the symbol.

    // -------------------------------------------------------------------------
    // Touch flag constants matching AMD's usage
    // -------------------------------------------------------------------------
    static constexpr DWORD TOUCH_BEGIN = POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
    static constexpr DWORD TOUCH_MOVE  = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
    static constexpr DWORD TOUCH_END   = POINTER_FLAG_UP;

    // -------------------------------------------------------------------------
    // Touch sorter — sort by pointer ID descending (AMD's TouchSorter)
    // -------------------------------------------------------------------------
    static bool TouchSorter(const POINTER_TOUCH_INFO& a, const POINTER_TOUCH_INFO& b)
    {
        return a.pointerInfo.pointerId > b.pointerInfo.pointerId;
    }

    // -------------------------------------------------------------------------
    // Constructor — initialize touch injection
    // AMD: InitializeTouchInjection(MAX_TOUCH_COUNT, TOUCH_FEEDBACK_NONE)
    // -------------------------------------------------------------------------
    WinTouchInjector::WinTouchInjector(ControllerManagerPtr pControllerManager)
        : TouchScreenController(pControllerManager)
    {
        m_bInitialized = (::InitializeTouchInjection(MAX_TOUCH_COUNT, TOUCH_FEEDBACK_NONE) != FALSE);
        if (m_bInitialized)
        {
            m_ScreenSize = GetScreenSize();
        }
    }

    // -------------------------------------------------------------------------
    // DefaultPointerTouchInfo — factory for POINTER_TOUCH_INFO
    // AMD sets touchMask = CONTACTAREA | ORIENTATION | PRESSURE,
    // orientation = 90, pressure = 512
    // -------------------------------------------------------------------------
    POINTER_TOUCH_INFO WinTouchInjector::DefaultPointerTouchInfo() const
    {
        POINTER_TOUCH_INFO info = {};
        std::memset(&info, 0, sizeof(info));
        info.pointerInfo = DefaultPointerInfo();
        info.touchMask = TOUCH_MASK_CONTACTAREA | TOUCH_MASK_ORIENTATION | TOUCH_MASK_PRESSURE;
        info.orientation = 90;
        info.pressure = 512;
        return info;
    }

    // -------------------------------------------------------------------------
    // DefaultPointerInfo — factory for POINTER_INFO
    // -------------------------------------------------------------------------
    POINTER_INFO WinTouchInjector::DefaultPointerInfo() const
    {
        POINTER_INFO info = {};
        std::memset(&info, 0, sizeof(info));
        info.pointerType = PT_TOUCH;
        return info;
    }

    // -------------------------------------------------------------------------
    // InjectTouchEvent — process touch event and inject into OS
    // AMD's ProcessInputEvent builds POINTER_TOUCH_INFO for each pointer,
    // updates the active touch list, sorts, injects, then removes ended touches
    // -------------------------------------------------------------------------
    void WinTouchInjector::InjectTouchEvent(const TouchEvent& touchEvent)
    {
        if (!m_bInitialized) return;

        const auto& pointers = touchEvent.GetPointers();
        if (pointers.empty()) return;

        int32_t action = touchEvent.GetAction();
        int32_t pointerId = (action & TOUCH_EVENT_ACTION_POINTER_INDEX_MASK)
                            >> TOUCH_EVENT_ACTION_POINTER_INDEX_SHIFT;
        int32_t maskedAction = (action & TOUCH_EVENT_ACTION_MASK);

        POINTER_TOUCH_INFO touchInfo = DefaultPointerTouchInfo();

        for (const auto& pointer : pointers)
        {
            POINTER_INFO pointerInfo = DefaultPointerInfo();
            pointerInfo.pointerId = static_cast<UINT32>(pointer.id);

            // Scale normalized coordinates to screen pixels
            pointerInfo.ptPixelLocation = {
                static_cast<LONG>(pointer.x * static_cast<double>(m_ScreenSize.width)),
                static_cast<LONG>(pointer.y * static_cast<double>(m_ScreenSize.height))
            };

            // Contact area (±2 pixels around contact point)
            LONG ptContactSize = 2;
            touchInfo.rcContact = {
                pointerInfo.ptPixelLocation.x - ptContactSize,
                pointerInfo.ptPixelLocation.y - ptContactSize,
                pointerInfo.ptPixelLocation.x + ptContactSize,
                pointerInfo.ptPixelLocation.y + ptContactSize
            };

            // Set pointer flags based on action
            switch (maskedAction)
            {
            case TOUCH_EVENT_ACTION_DOWN:
            case TOUCH_EVENT_ACTION_POINTER_DOWN:
                pointerInfo.pointerFlags = TOUCH_BEGIN;
                break;
            case TOUCH_EVENT_ACTION_MOVE:
                pointerInfo.pointerFlags = TOUCH_MOVE;
                break;
            case TOUCH_EVENT_ACTION_UP:
            case TOUCH_EVENT_ACTION_POINTER_UP:
                pointerInfo.pointerFlags = TOUCH_END;
                break;
            default:
                return;
            }

            touchInfo.pointerInfo = pointerInfo;
            UpdateTouch(touchInfo);
        }

        // Sort touches by pointer ID (descending) — AMD's TouchSorter
        std::sort(m_Touches.begin(), m_Touches.end(), &TouchSorter);

        // Inject all active touches
        BOOL result = ::InjectTouchInput(static_cast<UINT32>(m_Touches.size()), m_Touches.data());
        if (!result)
        {
            // Injection failed — clear all touches and reset
            m_Touches.clear();
            return;
        }

        // Remove ended touches after successful injection
        if (maskedAction == TOUCH_EVENT_ACTION_POINTER_UP ||
            maskedAction == TOUCH_EVENT_ACTION_UP)
        {
            RemoveTouch(static_cast<UINT32>(pointerId));
        }
    }

    // -------------------------------------------------------------------------
    // UpdateTouch — update existing pointer or add new one
    // AMD: if pointer exists, update it; otherwise mark existing as MOVE
    // and add new pointer if it's a BEGIN event
    // -------------------------------------------------------------------------
    void WinTouchInjector::UpdateTouch(const POINTER_TOUCH_INFO& touchInfo)
    {
        for (auto& existing : m_Touches)
        {
            if (existing.pointerInfo.pointerId == touchInfo.pointerInfo.pointerId)
            {
                existing = touchInfo;
                return;
            }
            else
            {
                // Other active pointers get MOVE flag during this frame
                existing.pointerInfo.pointerFlags = TOUCH_MOVE;
            }
        }

        // New pointer — only add if it's a BEGIN event
        if ((touchInfo.pointerInfo.pointerFlags & POINTER_FLAG_DOWN) == POINTER_FLAG_DOWN)
        {
            m_Touches.emplace_back(touchInfo);
        }
    }

    // -------------------------------------------------------------------------
    // RemoveTouch — remove ended pointer from active list
    // -------------------------------------------------------------------------
    void WinTouchInjector::RemoveTouch(UINT32 pointerId)
    {
        for (auto it = m_Touches.begin(); it != m_Touches.end(); ++it)
        {
            if (it->pointerInfo.pointerId == pointerId)
            {
                m_Touches.erase(it);
                break;
            }
        }
    }

    // -------------------------------------------------------------------------
    // GetScreenSize — multi-monitor aware screen size
    // AMD: if multiple monitors, use MonitorFromPoint with current cursor pos
    // -------------------------------------------------------------------------
    Size WinTouchInjector::GetScreenSize() const
    {
        if (::GetSystemMetrics(SM_CMONITORS) > 1)
        {
            POINT cursorPos = {};
            ::GetPhysicalCursorPos(&cursorPos);
            HMONITOR hMonitor = ::MonitorFromPoint(cursorPos, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            ::GetMonitorInfo(hMonitor, &mi);
            return {
                mi.rcMonitor.right - mi.rcMonitor.left,
                mi.rcMonitor.bottom - mi.rcMonitor.top
            };
        }

        return {
            ::GetSystemMetrics(SM_CXSCREEN),
            ::GetSystemMetrics(SM_CYSCREEN)
        };
    }

    // -------------------------------------------------------------------------
    // GetMousePosition — DPI-aware cursor position
    // AMD uses GetPhysicalCursorPos for accurate position
    // -------------------------------------------------------------------------
    bool WinTouchInjector::GetMousePosition(Point& pos) const
    {
        POINT pt = {};
        ::GetPhysicalCursorPos(&pt);
        pos = {pt.x, pt.y};
        return true;
    }

} // namespace nsdk::ctls::svr

#endif // _WIN32
