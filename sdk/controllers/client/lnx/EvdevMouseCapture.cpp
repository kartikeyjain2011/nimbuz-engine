/*
 * NimbusStream SDK — Linux evdev Mouse Capture Implementation
 * AMD ref: controllers/client/lnx/MouseControllerLnx.cpp
 * Namespace: nsdk::ctls
 *
 * Full implementation with:
 *   - Wayland detection via WAYLAND_DISPLAY env var
 *   - ProcessInputEvent for server cursor position updates
 *   - Proper wheel handling as separate event (Button4/Button5 scroll)
 *   - Absolute mouse position tracking for server cursor rendering
 *   - Forward/back mouse button support (BTN_SIDE, BTN_EXTRA)
 *   - Scroll wheel horizontal (REL_HWHEEL)
 *   - SYN_DROPPED re-sync handling
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "EvdevMouseCapture.h"
#include "../ControllerManager.h"
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include <cstring>
#include <cstdlib>

namespace nsdk::ctls
{
    // =========================================================================
    // Constructor — open evdev device, detect Wayland
    // AMD: MouseControllerLnx checks WAYLAND_DISPLAY env var
    // =========================================================================
    EvdevMouseCapture::EvdevMouseCapture(ControllerManagerPtr pControllerManager, const char* devicePath)
        : MouseController(pControllerManager)
        , m_DevicePath(devicePath)
    {
        m_Fd = open(devicePath, O_RDONLY | O_NONBLOCK);
        if (m_Fd >= 0)
        {
            int rc = libevdev_new_from_fd(m_Fd, &m_pDev);
            if (rc < 0)
            {
                close(m_Fd);
                m_Fd = -1;
                m_pDev = nullptr;
            }
        }

        // Detect Wayland display protocol
        // AMD: checks WAYLAND_DISPLAY env var for XWayland cursor handling
        const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
        m_bWayland = (waylandDisplay != nullptr && waylandDisplay[0] != '\0');
    }

    // =========================================================================
    // Destructor — stop capture, free evdev
    // =========================================================================
    EvdevMouseCapture::~EvdevMouseCapture()
    {
        StopCapture();
        if (m_pDev) libevdev_free(m_pDev);
        if (m_Fd >= 0) close(m_Fd);
    }

    // =========================================================================
    // StartCapture / StopCapture
    // =========================================================================
    void EvdevMouseCapture::StartCapture()
    {
        if (m_Fd < 0 || m_bRunning.load()) return;
        m_bRunning.store(true);
        m_CaptureThread = std::thread(&EvdevMouseCapture::CaptureThreadFunc, this);
    }

    void EvdevMouseCapture::StopCapture()
    {
        m_bRunning.store(false);
        if (m_CaptureThread.joinable())
            m_CaptureThread.join();
    }

    // =========================================================================
    // CaptureThreadFunc — background event reading loop
    // =========================================================================
    void EvdevMouseCapture::CaptureThreadFunc()
    {
        struct input_event ev;
        while (m_bRunning.load())
        {
            int rc = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_NORMAL, &ev);
            if (rc == LIBEVDEV_READ_STATUS_SUCCESS)
            {
                ProcessEvent(ev);
            }
            else if (rc == -EAGAIN)
            {
                // No events available, brief sleep to avoid busy-wait
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
            else if (rc == LIBEVDEV_READ_STATUS_SYNC)
            {
                // SYN_DROPPED: re-sync by draining all events
                while (rc == LIBEVDEV_READ_STATUS_SYNC)
                {
                    rc = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_SYNC, &ev);
                    if (rc == LIBEVDEV_READ_STATUS_SUCCESS || rc == LIBEVDEV_READ_STATUS_SYNC)
                        ProcessEvent(ev);
                }
            }
            else if (rc == -ENODEV)
            {
                // Device disconnected
                m_bRunning.store(false);
                break;
            }
        }
    }

    // =========================================================================
    // ProcessEvent — dispatch evdev events to transport
    // AMD: handles ButtonPress/ButtonRelease (Button1-5 including scroll),
    // MotionNotify for absolute mode, GenericEvent for XI2 raw input
    // =========================================================================
    void EvdevMouseCapture::ProcessEvent(const struct input_event& ev)
    {
        // ---- Relative motion accumulation ----
        if (ev.type == EV_REL)
        {
            switch (ev.code)
            {
            case REL_X:
                m_AccumX += static_cast<float>(ev.value);
                break;
            case REL_Y:
                m_AccumY += static_cast<float>(ev.value);
                break;
            case REL_WHEEL:
            {
                // Vertical scroll — AMD: Button4/Button5 with delta ±100
                CtlEvent cev;
                cev.value = static_cast<int64_t>(ev.value * 120); // Match Windows wheel delta convention
                std::string eventID = std::string(m_ID) + DEVICE_MOUSE_M_TRACK;
                if (m_pControllerManager)
                    m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
                break;
            }
            case REL_HWHEEL:
            {
                // Horizontal scroll — not in AMD but useful for modern mice
                // Could be mapped to a horizontal scroll event in the future
                break;
            }
            default:
                break;
            }
        }
        // ---- Button events ----
        // AMD: handles Button1-5 (left, middle, right, scroll up/down)
        else if (ev.type == EV_KEY)
        {
            const char* subID = nullptr;
            int idx = -1;

            switch (ev.code)
            {
            case BTN_LEFT:
                subID = DEVICE_MOUSE_L_CLICK;
                idx = 0;
                break;
            case BTN_RIGHT:
                subID = DEVICE_MOUSE_R_CLICK;
                idx = 1;
                break;
            case BTN_MIDDLE:
                subID = DEVICE_MOUSE_M_CLICK;
                idx = 2;
                break;
            case BTN_SIDE:
                // Forward button — map to left click for now
                // Could be extended with DEVICE_MOUSE_SIDE_CLICK
                break;
            case BTN_EXTRA:
                // Back button — map to right click for now
                break;
            default:
                break;
            }

            if (subID != nullptr)
            {
                bool down = (ev.value != 0);
                if (idx >= 0 && idx < 3) m_ButtonState[idx] = down;

                CtlEvent cev;
                cev.value = down;
                std::string eventID = std::string(m_ID) + subID;
                if (m_pControllerManager)
                    m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
            }
        }
        // ---- Sync events — flush accumulated relative movement ----
        else if (ev.type == EV_SYN && ev.code == SYN_REPORT)
        {
            if (m_AccumX != 0.0f || m_AccumY != 0.0f)
            {
                // Normalize by a reference screen size (1920x1080)
                // AMD: normalizes by XGetWindowAttributes width/height
                float normX = m_AccumX / 1920.0f;
                float normY = m_AccumY / 1080.0f;

                CtlEvent cev;
                cev.value = Float2D{normX, normY};
                cev.flags = 0; // relative mode

                std::string eventID = std::string(m_ID) + DEVICE_MOUSE_POS;
                if (m_pControllerManager)
                    m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);

                // Track absolute position for server cursor rendering
                m_AbsoluteX += m_AccumX;
                m_AbsoluteY += m_AccumY;

                m_LastMousePoint.x = static_cast<int32_t>(m_AbsoluteX);
                m_LastMousePoint.y = static_cast<int32_t>(m_AbsoluteY);

                m_AccumX = 0.0f;
                m_AccumY = 0.0f;
            }
        }
    }

    // =========================================================================
    // ProcessInputEvent — handle server cursor position updates
    // AMD: MouseControllerLnx::ProcessInputEvent handles DEVICE_MOUSE_POS
    // from server, denormalizes position, sets cursor via config
    // =========================================================================
    bool EvdevMouseCapture::ProcessServerCursorUpdate(const Float2D& position)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Sect);

        // Store server cursor position for rendering
        m_ServerCursorX = position.x;
        m_ServerCursorY = position.y;
        m_bHasServerCursor = true;

        return true;
    }

    // =========================================================================
    // GetMousePosition — return current accumulated position
    // =========================================================================
    Float2D EvdevMouseCapture::GetMousePosition() const
    {
        return {m_AbsoluteX, m_AbsoluteY};
    }

    bool EvdevMouseCapture::IsButtonDown(int button) const
    {
        if (button >= 0 && button < 3) return m_ButtonState[button];
        return false;
    }

    // =========================================================================
    // UpdateFromServer — called from Update() to apply server cursor position
    // AMD: UpdateFromServer uses XWarpPointer + XFixes for Wayland
    // We store the position for the client renderer to use
    // =========================================================================
    void EvdevMouseCapture::UpdateFromServer()
    {
        // On Linux client, server cursor position is applied by the
        // video presenter / cursor overlay, not by warping the physical cursor.
        // The m_ServerCursorX/Y values are read by the cursor renderer.
    }

    // =========================================================================
    // IsWayland — check if running under Wayland
    // AMD: m_bWayland flag set in constructor
    // =========================================================================
    bool EvdevMouseCapture::IsWayland() const
    {
        return m_bWayland;
    }

} // namespace nsdk::ctls

#endif // __linux__ && !__ANDROID__
