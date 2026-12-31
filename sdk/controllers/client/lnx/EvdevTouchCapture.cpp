/*
 * NimbusStream SDK — Linux evdev Multi-Touch Capture Implementation
 * AMD ref: controllers/client/lnx/X11TouchController.cpp
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "EvdevTouchCapture.h"
#include "../ControllerManager.h"
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include <chrono>

namespace nsdk::ctls
{
    EvdevTouchCapture::EvdevTouchCapture(ControllerManagerPtr pControllerManager, const char* devicePath)
        : ControllerBase(pControllerManager), m_DevicePath(devicePath)
    {
        m_ID = DEVICE_TOUCHSCREEN;
        m_Description = "Linux Touch";
        m_Fd = open(devicePath, O_RDONLY | O_NONBLOCK);
        if (m_Fd >= 0)
        {
            int rc = libevdev_new_from_fd(m_Fd, &m_pDev);
            if (rc < 0) { close(m_Fd); m_Fd = -1; m_pDev = nullptr; }
        }
        m_Slots.fill({});
    }

    EvdevTouchCapture::~EvdevTouchCapture()
    {
        StopCapture();
        if (m_pDev) libevdev_free(m_pDev);
        if (m_Fd >= 0) close(m_Fd);
    }

    void EvdevTouchCapture::StartCapture()
    {
        if (m_Fd < 0 || m_bRunning.load()) return;
        m_bRunning.store(true);
        m_CaptureThread = std::thread(&EvdevTouchCapture::CaptureThreadFunc, this);
    }

    void EvdevTouchCapture::StopCapture()
    {
        m_bRunning.store(false);
        if (m_CaptureThread.joinable()) m_CaptureThread.join();
    }

    void EvdevTouchCapture::CaptureThreadFunc()
    {
        struct input_event ev;
        while (m_bRunning.load())
        {
            int rc = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_NORMAL, &ev);
            if (rc == LIBEVDEV_READ_STATUS_SUCCESS)
                ProcessEvent(ev);
            else if (rc == -EAGAIN)
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            else if (rc == LIBEVDEV_READ_STATUS_SYNC)
                while (rc == LIBEVDEV_READ_STATUS_SYNC)
                    rc = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_SYNC, &ev);
        }
    }

    void EvdevTouchCapture::ProcessEvent(const struct input_event& ev)
    {
        if (ev.type == EV_ABS)
        {
            switch (ev.code)
            {
            case ABS_MT_SLOT:
                m_CurrentSlot = ev.value;
                if (m_CurrentSlot < 0 || m_CurrentSlot >= MAX_SLOTS) m_CurrentSlot = 0;
                break;
            case ABS_MT_TRACKING_ID:
                if (ev.value >= 0)
                {
                    m_Slots[m_CurrentSlot].trackingId = ev.value;
                    m_Slots[m_CurrentSlot].active = true;
                }
                else
                {
                    m_Slots[m_CurrentSlot].active = false;
                    m_Slots[m_CurrentSlot].trackingId = -1;
                }
                m_bDirty = true;
                break;
            case ABS_MT_POSITION_X:
                m_Slots[m_CurrentSlot].x = NormalizeAbs(ev.value, ev.code);
                m_bDirty = true;
                break;
            case ABS_MT_POSITION_Y:
                m_Slots[m_CurrentSlot].y = NormalizeAbs(ev.value, ev.code);
                m_bDirty = true;
                break;
            }
        }
        else if (ev.type == EV_SYN && ev.code == SYN_REPORT && m_bDirty)
        {
            FlushTouchFrame();
            m_bDirty = false;
        }
    }

    void EvdevTouchCapture::FlushTouchFrame()
    {
        int activeCount = 0;
        for (const auto& s : m_Slots)
            if (s.active) activeCount++;

        int32_t action = (activeCount > 0) ? TOUCH_EVENT_ACTION_MOVE : TOUCH_EVENT_ACTION_UP;
        auto now = std::chrono::steady_clock::now();
        int64_t ts = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

        TouchEvent touchEvent(action, ts);
        for (int i = 0; i < MAX_SLOTS; ++i)
        {
            if (m_Slots[i].active)
                touchEvent.AddPointer(m_Slots[i].trackingId, m_Slots[i].x, m_Slots[i].y);
        }

        auto data = touchEvent.Serialize();
        CtlEvent ev;
        ev.value = static_cast<int64_t>(touchEvent.GetPointerCount());
        std::string eventID = std::string(m_ID) + DEVICE_TOUCHSCREEN_TOUCH;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
    }

    float EvdevTouchCapture::NormalizeAbs(int value, int code) const
    {
        if (!m_pDev) return 0.0f;
        const struct input_absinfo* info = libevdev_get_abs_info(m_pDev, code);
        if (!info || info->maximum == info->minimum) return 0.0f;
        return static_cast<float>(value - info->minimum) / static_cast<float>(info->maximum - info->minimum);
    }

} // namespace nsdk::ctls

#endif
