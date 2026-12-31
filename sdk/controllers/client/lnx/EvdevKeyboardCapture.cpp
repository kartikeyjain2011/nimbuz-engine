/*
 * NimbusStream SDK — Linux evdev Keyboard Capture Implementation
 * AMD ref: controllers/client/lnx/KeyboardControllerLnx.cpp
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "EvdevKeyboardCapture.h"
#include "../ControllerManager.h"
#include "../../tbls/ScancodeTable.h"
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>

namespace nsdk::ctls
{
    EvdevKeyboardCapture::EvdevKeyboardCapture(ControllerManagerPtr pControllerManager, const char* devicePath)
        : KeyboardController(pControllerManager)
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
    }

    EvdevKeyboardCapture::~EvdevKeyboardCapture()
    {
        StopCapture();
        if (m_pDev) libevdev_free(m_pDev);
        if (m_Fd >= 0) close(m_Fd);
    }

    void EvdevKeyboardCapture::StartCapture()
    {
        if (m_Fd < 0 || m_bRunning.load()) return;
        m_bRunning.store(true);
        m_CaptureThread = std::thread(&EvdevKeyboardCapture::CaptureThreadFunc, this);
    }

    void EvdevKeyboardCapture::StopCapture()
    {
        m_bRunning.store(false);
        if (m_CaptureThread.joinable())
            m_CaptureThread.join();
    }

    void EvdevKeyboardCapture::CaptureThreadFunc()
    {
        struct input_event ev;
        while (m_bRunning.load())
        {
            int rc = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_NORMAL, &ev);
            if (rc == LIBEVDEV_READ_STATUS_SUCCESS)
            {
                if (ev.type == EV_KEY)
                    ProcessKeyEvent(ev);
            }
            else if (rc == -EAGAIN)
            {
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
            else if (rc == LIBEVDEV_READ_STATUS_SYNC)
            {
                while (rc == LIBEVDEV_READ_STATUS_SYNC)
                    rc = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_SYNC, &ev);
            }
        }
    }

    void EvdevKeyboardCapture::ProcessKeyEvent(const struct input_event& ev)
    {
        if (ev.value == 2) return; // Ignore key repeat (autorepeat)

        bool isUp = (ev.value == 0);
        uint16_t linuxKeycode = static_cast<uint16_t>(ev.code);

        // Map Linux keycode to Windows VK + scancode
        uint16_t winVK = 0;
        uint16_t winScancode = 0;
        bool extended = false;
        ScancodeTable::LinuxToWindows(linuxKeycode, winVK, winScancode, extended);

        // Pack: low 16 bits = VK, next 16 bits = scancode, high 32 bits = flags
        int64_t packed = static_cast<int64_t>(winVK & 0xFFFF);
        packed |= static_cast<int64_t>(winScancode & 0xFFFF) << 16;
        if (isUp)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);
        if (extended)
            packed |= static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED);

        CtlEvent cev;
        cev.value = packed;
        std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
    }

    void EvdevKeyboardCapture::ReleaseModifiers()
    {
        // Release all currently held modifier keys
        static const uint16_t modifiers[] = {
            KEY_LEFTSHIFT, KEY_RIGHTSHIFT, KEY_LEFTCTRL, KEY_RIGHTCTRL,
            KEY_LEFTALT, KEY_RIGHTALT, KEY_LEFTMETA, KEY_RIGHTMETA
        };

        if (m_pDev == nullptr) return;

        for (uint16_t key : modifiers)
        {
            if (libevdev_get_event_value(m_pDev, EV_KEY, key) != 0)
            {
                uint16_t winVK = 0, winSC = 0;
                bool ext = false;
                ScancodeTable::LinuxToWindows(key, winVK, winSC, ext);

                int64_t packed = static_cast<int64_t>(winVK & 0xFFFF);
                packed |= static_cast<int64_t>(winSC & 0xFFFF) << 16;
                packed |= static_cast<int64_t>(DEVICE_KEYBOARD_UP);
                if (ext) packed |= static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED);

                CtlEvent cev;
                cev.value = packed;
                std::string eventID = std::string(m_ID) + DEVICE_KEYBOARD_KEYS;
                if (m_pControllerManager)
                    m_pControllerManager->SendControllerEvent(eventID.c_str(), cev);
            }
        }
    }

} // namespace nsdk::ctls

#endif // __linux__ && !__ANDROID__
