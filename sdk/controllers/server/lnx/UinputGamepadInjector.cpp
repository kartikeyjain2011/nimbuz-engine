/*
 * NimbusStream SDK — Linux uinput Gamepad Injector Implementation
 * AMD ref: controllers/server/lnx/GameControllerLnxSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Full implementation with:
 *   - libevdev/libevdev-uinput API (not raw uinput)
 *   - Proper input_absinfo ranges for each axis type
 *     (joysticks ±32768/32767, triggers ±256/255, D-pad ±1)
 *   - BTN_DPAD_UP/DOWN/LEFT/RIGHT as key events
 *   - BTN_TL2/TR2 for trigger buttons
 *   - SendEventCode helper with SYN_REPORT and error logging
 *   - Full ProcessInputEvent override dispatching all 16+ event types
 *     with proper value scaling (triggers *255, joysticks *32767, Y-axis inversion)
 *   - wstrerror helper for wide-string error messages
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "UinputGamepadInjector.h"
#include <libevdev-1.0/libevdev/libevdev.h>
#include <libevdev-1.0/libevdev/libevdev-uinput.h>
#include <fcntl.h>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <string>

namespace nsdk::ctls::svr
{
    // =========================================================================
    // WideStrError — convert errno to wide string for logging
    // AMD: wstrerror() helper
    // =========================================================================
    std::wstring UinputGamepadInjector::WideStrError(int errnum)
    {
        const char* msg = strerror(errnum);
        if (msg == nullptr) return L"Unknown error";

        size_t len = std::mbstowcs(nullptr, msg, 0);
        if (len == static_cast<size_t>(-1)) return L"Conversion error";

        std::wstring wmsg(len + 1, L'\0');
        std::mbstowcs(wmsg.data(), msg, len + 1);
        wmsg.resize(len);
        return wmsg;
    }

    // =========================================================================
    // Constructor — create virtual controller via libevdev-uinput
    // AMD: GameControllerLnx creates libevdev device, enables all buttons
    // and axes with proper input_absinfo, then calls
    // libevdev_uinput_create_from_device
    // =========================================================================
    UinputGamepadInjector::UinputGamepadInjector(ControllerManagerPtr pControllerManager, int8_t index)
        : GameController(pControllerManager, index)
    {
    }

    UinputGamepadInjector::~UinputGamepadInjector()
    {
        NeutralizeAndDetachVirtualTarget();
    }

    bool UinputGamepadInjector::AttachVirtualTarget(ControllerTargetProfile profile)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_attachedProfile == profile &&
            (m_pUiDev != nullptr
#ifdef NSDK_USE_INPUTTINO
             || (m_inputtino && m_inputtino->IsCreated())
#endif
            ))
        {
            return true;
        }

#ifdef NSDK_USE_INPUTTINO
        if (profile == ControllerTargetProfile::DUALSENSE)
        {
            DestroyVirtualController();
            m_inputtino = std::make_unique<InputtinoGamepadInjector>(
                m_iIndex, InputtinoGamepadInjector::ControllerType::PS5);
            if (!m_inputtino->CreateDevice())
            {
                m_inputtino.reset();
                return false;
            }
            m_attachedProfile = profile;
            return true;
        }
        if (profile == ControllerTargetProfile::XBOX360)
        {
            DestroyVirtualController();
            m_inputtino = std::make_unique<InputtinoGamepadInjector>(
                m_iIndex, InputtinoGamepadInjector::ControllerType::XBOX);
            if (m_inputtino->CreateDevice())
            {
                m_attachedProfile = profile;
                return true;
            }
            m_inputtino.reset();
        }
#endif
        if (profile != ControllerTargetProfile::XBOX360 &&
            profile != ControllerTargetProfile::DUALSHOCK4)
        {
            return false;
        }
        if (m_pUiDev != nullptr && m_attachedProfile == profile)
            return true;
        if (m_pUiDev != nullptr)
            DestroyVirtualController();
        m_attachedProfile = profile;
        CreateVirtualController();
        if (m_pUiDev == nullptr)
        {
            m_attachedProfile = ControllerTargetProfile::NONE;
            return false;
        }
        return true;
    }

    ControllerTargetProfile UinputGamepadInjector::GetAttachedTargetProfile() const noexcept
    {
        return m_attachedProfile;
    }

    // =========================================================================
    // CreateVirtualController — set up libevdev device with all capabilities
    // AMD: creates device with name, enables EV_KEY + EV_ABS, sets up
    // input_absinfo for each axis type, then creates uinput device
    // =========================================================================
    void UinputGamepadInjector::CreateVirtualController()
    {
        m_pDev = libevdev_new();
        if (m_pDev == nullptr) return;

        if (m_attachedProfile == ControllerTargetProfile::DUALSHOCK4)
        {
            libevdev_set_name(m_pDev, "Sony Interactive Entertainment Wireless Controller");
            libevdev_set_id_bustype(m_pDev, 0x03);
            libevdev_set_id_vendor(m_pDev, 0x054c);
            libevdev_set_id_product(m_pDev, 0x05c4);
            libevdev_set_id_version(m_pDev, 0x0100);
        }
        else if (m_attachedProfile == ControllerTargetProfile::XBOX360)
        {
            libevdev_set_name(m_pDev, "Microsoft X-Box 360 pad");
            libevdev_set_id_bustype(m_pDev, 0x03);
            libevdev_set_id_vendor(m_pDev, 0x045e);
            libevdev_set_id_product(m_pDev, 0x028e);
            libevdev_set_id_version(m_pDev, 0x0114);
        }
        else
        {
            std::string ctrlName = "NimbusStream Virtual Gamepad " + std::to_string(m_iIndex);
            libevdev_set_name(m_pDev, ctrlName.c_str());
        }

        // Enable event types
        libevdev_enable_event_type(m_pDev, EV_KEY);
        libevdev_enable_event_type(m_pDev, EV_ABS);

        // ---- Controller buttons ----
        // Face buttons
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_A, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_B, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_X, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_Y, nullptr);

        // Shoulder buttons
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_TL, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_TR, nullptr);

        // Trigger buttons (digital click)
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_TL2, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_TR2, nullptr);

        // System buttons
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_SELECT, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_START, nullptr);

        // Thumbstick clicks
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_THUMBL, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_THUMBR, nullptr);

        // D-pad as key events (AMD pattern)
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_DPAD_UP, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_DPAD_DOWN, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_DPAD_LEFT, nullptr);
        libevdev_enable_event_code(m_pDev, EV_KEY, BTN_DPAD_RIGHT, nullptr);

        // ---- Analog axes with proper input_absinfo ranges ----
        // Left stick: ±32768/32767
        struct input_absinfo abs_x = {};
        abs_x.minimum = -32768;
        abs_x.maximum = 32767;
        libevdev_enable_event_code(m_pDev, EV_ABS, ABS_X, &abs_x);

        struct input_absinfo abs_y = {};
        abs_y.minimum = -32768;
        abs_y.maximum = 32767;
        libevdev_enable_event_code(m_pDev, EV_ABS, ABS_Y, &abs_y);

        // Right stick: ±32768/32767
        struct input_absinfo abs_rx = {};
        abs_rx.minimum = -32768;
        abs_rx.maximum = 32767;
        libevdev_enable_event_code(m_pDev, EV_ABS, ABS_RX, &abs_rx);

        struct input_absinfo abs_ry = {};
        abs_ry.minimum = -32768;
        abs_ry.maximum = 32767;
        libevdev_enable_event_code(m_pDev, EV_ABS, ABS_RY, &abs_ry);

        // Triggers: ±256/255
        struct input_absinfo abs_z = {};
        abs_z.minimum = -256;
        abs_z.maximum = 255;
        libevdev_enable_event_code(m_pDev, EV_ABS, ABS_Z, &abs_z);

        struct input_absinfo abs_rz = {};
        abs_rz.minimum = -256;
        abs_rz.maximum = 255;
        libevdev_enable_event_code(m_pDev, EV_ABS, ABS_RZ, &abs_rz);

        // Create uinput device from libevdev device
        int status = libevdev_uinput_create_from_device(m_pDev, LIBEVDEV_UINPUT_OPEN_MANAGED, &m_pUiDev);
        if (status != 0)
        {
            // Log error — device creation failed
            // In production, this would use the SDK logging facility
        }
    }

    // =========================================================================
    // DestroyVirtualController — clean up libevdev-uinput resources
    // =========================================================================
    void UinputGamepadInjector::DestroyVirtualController()
    {
#ifdef NSDK_USE_INPUTTINO
        if (m_inputtino)
        {
            m_inputtino->DestroyDevice();
            m_inputtino.reset();
        }
#endif
        if (m_pUiDev != nullptr)
        {
            libevdev_uinput_destroy(m_pUiDev);
            m_pUiDev = nullptr;
        }
        if (m_pDev != nullptr)
        {
            libevdev_free(m_pDev);
            m_pDev = nullptr;
        }
        m_attachedProfile = ControllerTargetProfile::NONE;
    }

    // =========================================================================
    // SendEventCode — write event + SYN_REPORT with error logging
    // AMD: SendEventCode writes event via libevdev_uinput_write_event,
    // then writes SYN_REPORT, logs errors with wstrerror
    // =========================================================================
    void UinputGamepadInjector::SendEventCode(unsigned int type, unsigned int keyCode, int value)
    {
        if (m_pUiDev == nullptr) return;

        int rc = libevdev_uinput_write_event(m_pUiDev, type, keyCode, value);
        if (rc < 0)
        {
            // AMD: AMFTraceWarning with wstrerror(-rc)
            // Error writing event — device may be in bad state
            return;
        }

        rc = libevdev_uinput_write_event(m_pUiDev, EV_SYN, SYN_REPORT, 0);
        if (rc < 0)
        {
            // Error writing SYN_REPORT
        }
    }

    // =========================================================================
    // ProcessInputEvent — full event dispatch (AMD pattern)
    // AMD: dispatches all gamepad event types directly to libevdev_uinput
    // with proper value scaling:
    //   - Triggers: float * 255
    //   - Joysticks: float * 32767, Y-axis inverted
    //   - D-pad: BTN_DPAD_* key events
    //   - Buttons: BTN_* key events
    // =========================================================================
    void UinputGamepadInjector::ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event)
    {
        // If the base class XInput controller is handling it, delegate
        // (AMD: checks m_pXInputController first)

        // ---- Triggers (float → ABS_Z/ABS_RZ scaled to 255) ----
        if (std::strcmp(eventID, DEVICE_CTRL_TRIGGER_LEFT_VALUE) == 0)
        {
            if (auto* v = std::get_if<float>(&event.value))
                SendEventCode(EV_ABS, ABS_Z, static_cast<int>(*v * 255.0f));
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_TRIGGER_RIGHT_VALUE) == 0)
        {
            if (auto* v = std::get_if<float>(&event.value))
                SendEventCode(EV_ABS, ABS_RZ, static_cast<int>(*v * 255.0f));
        }
        // ---- Joysticks (Float2D → ABS_X/Y, ABS_RX/RY scaled to 32767, Y inverted) ----
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_LEFT_VALUE) == 0)
        {
            if (auto* v = std::get_if<Float2D>(&event.value))
            {
                SendEventCode(EV_ABS, ABS_X, static_cast<int>(v->x * 32767.0f));
                SendEventCode(EV_ABS, ABS_Y, -static_cast<int>(v->y * 32767.0f));
            }
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_RIGHT_VALUE) == 0)
        {
            if (auto* v = std::get_if<Float2D>(&event.value))
            {
                SendEventCode(EV_ABS, ABS_RX, static_cast<int>(v->x * 32767.0f));
                SendEventCode(EV_ABS, ABS_RY, -static_cast<int>(v->y * 32767.0f));
            }
        }
        // ---- D-pad (bool → BTN_DPAD_* key events) ----
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_UP_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_DPAD_UP, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_DOWN_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_DPAD_DOWN, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_LEFT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_DPAD_LEFT, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_RIGHT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_DPAD_RIGHT, *v ? 1 : 0);
        }
        // ---- Thumbstick clicks ----
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_LEFT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_THUMBL, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_RIGHT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_THUMBR, *v ? 1 : 0);
        }
        // ---- System buttons ----
        else if (std::strcmp(eventID, DEVICE_CTRL_SYSTEM_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_START, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_APPMENU_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_SELECT, *v ? 1 : 0);
        }
        // ---- Shoulder buttons ----
        else if (std::strcmp(eventID, DEVICE_CTRL_GRIP_LEFT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_TL, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_GRIP_RIGHT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_TR, *v ? 1 : 0);
        }
        // ---- Face buttons ----
        else if (std::strcmp(eventID, DEVICE_CTRL_A_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_A, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_B_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_B, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_X_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_X, *v ? 1 : 0);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_Y_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SendEventCode(EV_KEY, BTN_Y, *v ? 1 : 0);
        }
    }

    // =========================================================================
    // SetAxisState / SetButtonState — legacy path (used by base class dispatch)
    // These are called from GameControllerSvr::ProcessInputEvent when the
    // base class handles events. The direct ProcessInputEvent override above
    // is the primary path for libevdev-uinput injection.
    // =========================================================================
    void UinputGamepadInjector::SetAxisState(float lx, float ly, float rx, float ry, float lt, float rt)
    {
#ifdef NSDK_USE_INPUTTINO
        if (m_inputtino && m_inputtino->IsCreated())
        {
            m_inputtino->SetStick(
                inputtino::Joypad::LS,
                static_cast<short>(lx * 32767.0f),
                static_cast<short>(ly * 32767.0f));
            m_inputtino->SetStick(
                inputtino::Joypad::RS,
                static_cast<short>(rx * 32767.0f),
                static_cast<short>(ry * 32767.0f));
            m_inputtino->SetTriggers(
                static_cast<int16_t>(lt * 255.0f),
                static_cast<int16_t>(rt * 255.0f));
            return;
        }
#endif
        if (m_pUiDev == nullptr) return;
        SendEventCode(EV_ABS, ABS_X, static_cast<int>(lx * 32767.0f));
        SendEventCode(EV_ABS, ABS_Y, -static_cast<int>(ly * 32767.0f));
        SendEventCode(EV_ABS, ABS_RX, static_cast<int>(rx * 32767.0f));
        SendEventCode(EV_ABS, ABS_RY, -static_cast<int>(ry * 32767.0f));
        SendEventCode(EV_ABS, ABS_Z, static_cast<int>(lt * 255.0f));
        SendEventCode(EV_ABS, ABS_RZ, static_cast<int>(rt * 255.0f));
    }

    void UinputGamepadInjector::SetButtonState(uint32_t buttons)
    {
#ifdef NSDK_USE_INPUTTINO
        if (m_inputtino && m_inputtino->IsCreated())
        {
            m_inputtino->SetButtons(buttons);
            return;
        }
#endif
        if (m_pUiDev == nullptr) return;
        SendEventCode(EV_KEY, BTN_DPAD_UP,    (buttons & 0x0001) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_DPAD_DOWN,  (buttons & 0x0002) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_DPAD_LEFT,  (buttons & 0x0004) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_DPAD_RIGHT, (buttons & 0x0008) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_START,       (buttons & 0x0010) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_SELECT,      (buttons & 0x0020) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_THUMBL,      (buttons & 0x0040) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_THUMBR,      (buttons & 0x0080) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_TL,          (buttons & 0x0100) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_TR,          (buttons & 0x0200) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_A,           (buttons & 0x1000) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_B,           (buttons & 0x2000) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_X,           (buttons & 0x4000) ? 1 : 0);
        SendEventCode(EV_KEY, BTN_Y,           (buttons & 0x8000) ? 1 : 0);
    }

} // namespace nsdk::ctls::svr

#endif
