/*
 * NimbusStream SDK — Linux uinput Touch Injector Implementation
 * AMD ref: controllers/server/lnx/TouchScreenControllerLnxSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "UinputTouchInjector.h"
#include <fcntl.h>
#include <unistd.h>
#include <linux/uinput.h>
#include <cstring>

namespace nsdk::ctls::svr
{
    UinputTouchInjector::UinputTouchInjector(ControllerManagerPtr pControllerManager)
        : TouchScreenController(pControllerManager)
    {
        CreateDevice();
    }

    UinputTouchInjector::~UinputTouchInjector() { DestroyDevice(); }

    void UinputTouchInjector::CreateDevice()
    {
        m_Fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (m_Fd < 0) return;

        ioctl(m_Fd, UI_SET_EVBIT, EV_ABS);
        ioctl(m_Fd, UI_SET_EVBIT, EV_KEY);
        ioctl(m_Fd, UI_SET_KEYBIT, BTN_TOUCH);
        ioctl(m_Fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);

        uint16_t absCodes[] = {ABS_MT_SLOT, ABS_MT_TRACKING_ID, ABS_MT_POSITION_X, ABS_MT_POSITION_Y, ABS_X, ABS_Y};
        for (auto c : absCodes) ioctl(m_Fd, UI_SET_ABSBIT, c);

        auto setupAbs = [this](uint16_t code, int32_t min, int32_t max) {
            struct uinput_abs_setup s = {};
            s.code = code; s.absinfo.minimum = min; s.absinfo.maximum = max;
            ioctl(m_Fd, UI_ABS_SETUP, &s);
        };

        setupAbs(ABS_MT_SLOT, 0, 9);
        setupAbs(ABS_MT_TRACKING_ID, 0, 65535);
        setupAbs(ABS_MT_POSITION_X, 0, m_ScreenW);
        setupAbs(ABS_MT_POSITION_Y, 0, m_ScreenH);
        setupAbs(ABS_X, 0, m_ScreenW);
        setupAbs(ABS_Y, 0, m_ScreenH);

        struct uinput_setup setup = {};
        std::strncpy(setup.name, "NimbusStream Virtual Touch", UINPUT_MAX_NAME_SIZE - 1);
        setup.id.bustype = BUS_USB;
        setup.id.vendor = 0x1234;
        setup.id.product = 0x567B;
        setup.id.version = 1;
        ioctl(m_Fd, UI_DEV_SETUP, &setup);
        ioctl(m_Fd, UI_DEV_CREATE);
    }

    void UinputTouchInjector::DestroyDevice()
    {
        if (m_Fd >= 0) { ioctl(m_Fd, UI_DEV_DESTROY); close(m_Fd); m_Fd = -1; }
    }

    void UinputTouchInjector::EmitEvent(uint16_t type, uint16_t code, int32_t value)
    {
        struct input_event ev = {};
        ev.type = type; ev.code = code; ev.value = value;
        if (write(m_Fd, &ev, sizeof(ev)) < 0) { /* ignore */ }
    }

    void UinputTouchInjector::InjectTouchEvent(const TouchEvent& touchEvent)
    {
        if (m_Fd < 0) return;

        const auto& pointers = touchEvent.GetPointers();
        int32_t action = touchEvent.GetAction() & TOUCH_EVENT_ACTION_MASK;

        for (size_t i = 0; i < pointers.size(); ++i)
        {
            EmitEvent(EV_ABS, ABS_MT_SLOT, static_cast<int32_t>(i));

            if (action == TOUCH_EVENT_ACTION_UP || action == TOUCH_EVENT_ACTION_POINTER_UP)
            {
                EmitEvent(EV_ABS, ABS_MT_TRACKING_ID, -1);
            }
            else
            {
                EmitEvent(EV_ABS, ABS_MT_TRACKING_ID, pointers[i].id);
                EmitEvent(EV_ABS, ABS_MT_POSITION_X, static_cast<int32_t>(pointers[i].x * m_ScreenW));
                EmitEvent(EV_ABS, ABS_MT_POSITION_Y, static_cast<int32_t>(pointers[i].y * m_ScreenH));
            }
        }

        bool anyDown = (action == TOUCH_EVENT_ACTION_DOWN || action == TOUCH_EVENT_ACTION_POINTER_DOWN || action == TOUCH_EVENT_ACTION_MOVE);
        EmitEvent(EV_KEY, BTN_TOUCH, anyDown ? 1 : 0);
        EmitEvent(EV_SYN, SYN_REPORT, 0);
    }

} // namespace nsdk::ctls::svr

#endif
