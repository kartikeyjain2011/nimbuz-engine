/*
 * NimbusStream SDK — Linux evdev Multi-Touch Capture (Client)
 * AMD ref: controllers/client/lnx/X11TouchController.h
 * Namespace: nsdk::ctls
 *
 * Multi-touch protocol B (ABS_MT_SLOT) via libevdev.
 * Sends TouchEvent through transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../ControllerBase.h"
#include "../TouchEvent.h"
#include <libevdev-1.0/libevdev/libevdev.h>
#include <thread>
#include <atomic>
#include <array>

namespace nsdk::ctls
{
    class EvdevTouchCapture : public ControllerBase
    {
    public:
        EvdevTouchCapture(ControllerManagerPtr pControllerManager, const char* devicePath);
        virtual ~EvdevTouchCapture();

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::TOUCHSCREEN; }
        void Update() override {}

        void StartCapture();
        void StopCapture();

    private:
        static constexpr int MAX_SLOTS = 10;
        struct SlotState { int32_t trackingId = -1; float x = 0; float y = 0; bool active = false; };

        void CaptureThreadFunc();
        void ProcessEvent(const struct input_event& ev);
        void FlushTouchFrame();
        float NormalizeAbs(int value, int code) const;

        std::string             m_DevicePath;
        struct libevdev*        m_pDev = nullptr;
        int                     m_Fd = -1;
        std::thread             m_CaptureThread;
        std::atomic<bool>       m_bRunning{false};
        int                     m_CurrentSlot = 0;
        std::array<SlotState, MAX_SLOTS> m_Slots;
        bool                    m_bDirty = false;
    };

} // namespace nsdk::ctls

#endif
