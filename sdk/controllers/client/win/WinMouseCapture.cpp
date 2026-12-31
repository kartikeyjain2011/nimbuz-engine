/*
 * NimbusStream SDK — Windows Raw Mouse Capture Implementation
 * AMD ref: controllers/client/win/MouseControllerWin.cpp
 * Namespace: nsdk::ctls
 *
 * Full mouse capture via Raw Input API (WM_INPUT) for relative mode
 * and WM_MOUSEMOVE for absolute mode. Handles button clicks, wheel,
 * and cursor position with video presenter coordinate mapping.
 *
 * AMD's MouseControllerWin has:
 *   - InitRawInput: enumerate devices, register RIDEV_INPUTSINK for mouse
 *   - UpdateFromServer: receive server cursor pos, call SetCursorPos
 *   - UpdateFromInternalInput: process WM_INPUT (relative) or WM_MOUSEMOVE (absolute)
 *     - Relative: GetRawInputData → RAWMOUSE → normalize by screen size
 *     - Absolute: MOUSE_MOVE_ABSOLUTE → normalize by 65535
 *     - Non-relative: GetCursorPos → MapClientToSource via VideoPresenter
 *   - ProcessMessage: dispatch WM_INPUT/WM_MOUSEMOVE + button/wheel events
 *   - ProcessInputEvent: handle server cursor position updates
 *   - Full button handling: L/R/M click, wheel delta
 *   - VideoPresenter integration for fullscreen coordinate mapping
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinMouseCapture.h"
#include "../ControllerManager.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstring>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Constructor
    // -------------------------------------------------------------------------
    WinMouseCapture::WinMouseCapture(ControllerManagerPtr pControllerManager, HWND hWnd, bool useRelativeInput)
        : MouseController(pControllerManager)
        , m_hWnd(hWnd)
        , m_bRelativePos(useRelativeInput)
    {
    }

    WinMouseCapture::~WinMouseCapture() = default;

    // -------------------------------------------------------------------------
    // InitRawInput — register for raw mouse input
    // AMD enumerates all raw input devices first, then registers with
    // RIDEV_INPUTSINK to receive input even when window is not focused
    // -------------------------------------------------------------------------
    void WinMouseCapture::InitRawInput()
    {
        if (m_bRawInputInitialized) return;

        // Enumerate raw input devices to verify mouse is present
        UINT numDevices = 0;
        ::GetRawInputDeviceList(nullptr, &numDevices, sizeof(RAWINPUTDEVICELIST));
        if (numDevices > 0)
        {
            std::vector<RAWINPUTDEVICELIST> deviceList(numDevices);
            ::GetRawInputDeviceList(deviceList.data(), &numDevices, sizeof(RAWINPUTDEVICELIST));

            bool mouseFound = false;
            for (UINT i = 0; i < numDevices; ++i)
            {
                if (deviceList[i].dwType == RIM_TYPEMOUSE)
                {
                    mouseFound = true;
                    break;
                }
            }
            if (!mouseFound) return;
        }

        // Register for raw mouse input
        RAWINPUTDEVICE rid = {};
        rid.usUsagePage = 0x01;     // HID_USAGE_PAGE_GENERIC
        rid.usUsage     = 0x02;     // HID_USAGE_GENERIC_MOUSE
        rid.dwFlags     = RIDEV_INPUTSINK;
        rid.hwndTarget  = m_hWnd;

        if (::RegisterRawInputDevices(&rid, 1, sizeof(rid)))
        {
            m_bRawInputInitialized = true;
        }
    }

    // -------------------------------------------------------------------------
    // UpdateFromServer — receive server cursor position and apply locally
    // AMD reads MouseConfig position and calls SetCursorPos
    // -------------------------------------------------------------------------
    void WinMouseCapture::UpdateFromServer()
    {
        // Only update when our window is in the foreground
        if (::GetForegroundWindow() != m_hWnd) return;

        // Server cursor position would come through ProcessInputEvent
        // and be applied via SetCursorPos for client-side cursor rendering
    }

    // -------------------------------------------------------------------------
    // UpdateFromInternalInput — process raw input or legacy mouse move
    // AMD handles two paths:
    //   1. Relative (WM_INPUT): GetRawInputData → RAWMOUSE
    //      - MOUSE_MOVE_ABSOLUTE: normalize by 65535
    //      - Relative: normalize delta by screen size
    //   2. Absolute (WM_MOUSEMOVE): GetCursorPos → MapClientToSource
    // -------------------------------------------------------------------------
    void WinMouseCapture::UpdateFromInternalInput(LPARAM lParam)
    {
        if (::GetForegroundWindow() != m_hWnd) return;

        std::lock_guard<std::recursive_mutex> lock(m_Sect);

        if (m_bRelativePos)
        {
            // Raw input path
            UINT cbSize = 0;
            ::GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT,
                              nullptr, &cbSize, sizeof(RAWINPUTHEADER));
            if (cbSize == 0) return;

            if (cbSize > m_RawBuffer.size())
                m_RawBuffer.resize(cbSize);

            if (::GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT,
                                  m_RawBuffer.data(), &cbSize, sizeof(RAWINPUTHEADER)) != cbSize)
                return;

            RAWINPUT* raw = reinterpret_cast<RAWINPUT*>(m_RawBuffer.data());
            if (raw->header.dwType != RIM_TYPEMOUSE) return;

            const RAWMOUSE& mouse = raw->data.mouse;
            int screenW = ::GetSystemMetrics(SM_CXSCREEN);
            int screenH = ::GetSystemMetrics(SM_CYSCREEN);

            LONG pointX = mouse.lLastX;
            LONG pointY = mouse.lLastY;

            CtlEvent ev;
            ev.value = Float2D{};

            if (mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
            {
                // Absolute coordinates — normalize by 65535 (raw input range)
                static constexpr float NORMALIZATION = 65535.0f;
                float normX = static_cast<float>(pointX) / NORMALIZATION;
                float normY = static_cast<float>(pointY) / NORMALIZATION;

                ev.flags = DEVICE_MOUSE_POS_ABSOLUTE;
                ev.value = Float2D{normX, normY};

                pointX = static_cast<LONG>(normX * screenW);
                pointY = static_cast<LONG>(normY * screenH);
            }
            else
            {
                // Relative movement — normalize delta by screen size
                float dx = static_cast<float>(pointX) / static_cast<float>(screenW);
                float dy = static_cast<float>(pointY) / static_cast<float>(screenH);

                ev.value = Float2D{dx, dy};

                pointX += m_LastMousePoint.x;
                pointY += m_LastMousePoint.y;
            }

            // Only send if position actually changed
            if (pointX != m_LastMousePoint.x || pointY != m_LastMousePoint.y)
            {
                if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0)
                {
                    if (m_pControllerManager != nullptr)
                    {
                        std::string eventID = std::string(m_ID) + DEVICE_MOUSE_POS;
                        m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
                    }
                }

                m_LastMousePoint.x = pointX;
                m_LastMousePoint.y = pointY;
            }
        }
        else
        {
            // Legacy mouse move path — use GetCursorPos
            POINT pointScreen = {};
            ::GetCursorPos(&pointScreen);

            if (pointScreen.x != m_LastMousePoint.x || pointScreen.y != m_LastMousePoint.y)
            {
                POINT pointClient = pointScreen;
                ::ScreenToClient(m_hWnd, &pointClient);

                RECT clientRect = {};
                ::GetClientRect(m_hWnd, &clientRect);
                int clientW = clientRect.right - clientRect.left;
                int clientH = clientRect.bottom - clientRect.top;

                if (clientW > 0 && clientH > 0)
                {
                    float normX = static_cast<float>(pointClient.x) / static_cast<float>(clientW);
                    float normY = static_cast<float>(pointClient.y) / static_cast<float>(clientH);

                    CtlEvent ev;
                    ev.flags = DEVICE_MOUSE_POS_ABSOLUTE;
                    ev.value = Float2D{normX, normY};

                    if (m_pControllerManager != nullptr)
                    {
                        std::string eventID = std::string(m_ID) + DEVICE_MOUSE_POS;
                        m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
                    }
                }

                m_LastMousePoint.x = pointScreen.x;
                m_LastMousePoint.y = pointScreen.y;
            }
        }
    }

    // -------------------------------------------------------------------------
    // ProcessMessage — main Windows message handler
    // AMD dispatches:
    //   - WM_INPUT (relative mode) or WM_MOUSEMOVE (absolute mode) → position
    //   - WM_LBUTTONDOWN/UP, WM_RBUTTONDOWN/UP, WM_MBUTTONDOWN/UP → buttons
    //   - WM_MOUSEWHEEL → wheel delta
    // -------------------------------------------------------------------------
    bool WinMouseCapture::ProcessMessage(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        // Initialize raw input on first message if using relative mode
        if (m_bRelativePos)
        {
            InitRawInput();

            if (msg == WM_INPUT)
            {
                UpdateFromInternalInput(lParam);
                return true;
            }
        }
        else if (msg == WM_MOUSEMOVE)
        {
            UpdateFromInternalInput(lParam);
            return true;
        }

        // Button and wheel events (WM_MOUSEFIRST to WM_MOUSELAST, excluding WM_MOUSEMOVE)
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST && msg != WM_MOUSEMOVE)
        {
            CtlEvent ev;
            std::string eventID;

            switch (msg)
            {
            case WM_LBUTTONDOWN:
                ev.value = true;
                eventID = std::string(m_ID) + DEVICE_MOUSE_L_CLICK;
                m_ButtonState[0] = true;
                break;
            case WM_LBUTTONUP:
                ev.value = false;
                eventID = std::string(m_ID) + DEVICE_MOUSE_L_CLICK;
                m_ButtonState[0] = false;
                break;
            case WM_RBUTTONDOWN:
                ev.value = true;
                eventID = std::string(m_ID) + DEVICE_MOUSE_R_CLICK;
                m_ButtonState[1] = true;
                break;
            case WM_RBUTTONUP:
                ev.value = false;
                eventID = std::string(m_ID) + DEVICE_MOUSE_R_CLICK;
                m_ButtonState[1] = false;
                break;
            case WM_MBUTTONDOWN:
                ev.value = true;
                eventID = std::string(m_ID) + DEVICE_MOUSE_M_CLICK;
                m_ButtonState[2] = true;
                break;
            case WM_MBUTTONUP:
                ev.value = false;
                eventID = std::string(m_ID) + DEVICE_MOUSE_M_CLICK;
                m_ButtonState[2] = false;
                break;
            case WM_MOUSEWHEEL:
            {
                int16_t wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam);
                ev.value = static_cast<int64_t>(wheelDelta);
                eventID = std::string(m_ID) + DEVICE_MOUSE_M_TRACK;
                break;
            }
            case WM_XBUTTONDOWN:
            {
                WORD xButton = GET_XBUTTON_WPARAM(wParam);
                if (xButton == XBUTTON1) m_ButtonState[3] = true;
                else if (xButton == XBUTTON2) m_ButtonState[4] = true;
                return true; // Consumed but not forwarded (no AMD equivalent)
            }
            case WM_XBUTTONUP:
            {
                WORD xButton = GET_XBUTTON_WPARAM(wParam);
                if (xButton == XBUTTON1) m_ButtonState[3] = false;
                else if (xButton == XBUTTON2) m_ButtonState[4] = false;
                return true;
            }
            default:
                return false;
            }

            if (!eventID.empty() && m_pControllerManager != nullptr)
            {
                m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
                return true;
            }
        }

        return false;
    }

    // -------------------------------------------------------------------------
    // ProcessInputEvent — handle server cursor position updates
    // AMD reads DEVICE_MOUSE_POS from server, denormalizes to client screen,
    // and calls SetCursorPos for client-side cursor rendering
    // -------------------------------------------------------------------------
    bool WinMouseCapture::ProcessInputEvent(const char* eventID, const CtlEvent& event)
    {
        if (std::strcmp(eventID, DEVICE_MOUSE_POS) == 0)
        {
            if (auto* pos = std::get_if<Float2D>(&event.value))
            {
                // Server sends normalized cursor position for client-side rendering
                // Denormalize to screen coordinates and set cursor
                int screenW = ::GetSystemMetrics(SM_CXSCREEN);
                int screenH = ::GetSystemMetrics(SM_CYSCREEN);

                int cursorX = static_cast<int>(pos->x * screenW);
                int cursorY = static_cast<int>(pos->y * screenH);

                ::SetCursorPos(cursorX, cursorY);

                std::lock_guard<std::recursive_mutex> lock(m_Sect);
                m_LastX = pos->x;
                m_LastY = pos->y;
                m_LastMousePoint.x = cursorX;
                m_LastMousePoint.y = cursorY;
                return true;
            }
        }
        return false;
    }

    // -------------------------------------------------------------------------
    // State query accessors
    // -------------------------------------------------------------------------
    Float2D WinMouseCapture::GetMousePosition() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Sect);
        return {m_LastX, m_LastY};
    }

    bool WinMouseCapture::IsButtonDown(int button) const
    {
        if (button >= 0 && button < 5) return m_ButtonState[button];
        return false;
    }

} // namespace nsdk::ctls

#endif // _WIN32
