/*
 * NimbusStream SDK — Linux evdev Gamepad Capture Implementation
 * AMD ref: controllers/client/lnx/GameControllerLnx.cpp
 * Namespace: nsdk::ctls
 *
 * Full implementation with:
 *   - USB/Bluetooth connection type handling with axis remapping
 *   - Event code remapping via m_EventMap (USB swaps ABS_RY↔ABS_RZ etc.)
 *   - Bluetooth axis shift (32768/32767)
 *   - OnConnectionEstablished/Terminated sending device connected/disconnected
 *   - ControlState tracking with state.updated flag
 *   - ENODEV error handling returning device-lost status
 *   - BTN_MODE button support
 *   - Force feedback via EV_FF
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "EvdevGamepadCapture.h"
#include "../ControllerManager.h"
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <cerrno>
#include <cstring>
#include <cmath>

namespace nsdk::ctls
{
    // =========================================================================
    // Constructor — open evdev device, detect connection type, build event map
    // AMD: GameController(pControllerManager, dev, index, connection)
    // =========================================================================
    EvdevGamepadCapture::EvdevGamepadCapture(ControllerManagerPtr pControllerManager,
                                             const char* devicePath, int32_t index,
                                             ConnectionType connection)
        : GameControllerBase(pControllerManager, index)
        , m_DevicePath(devicePath)
        , m_ConnectionType(connection)
    {
        m_Fd = open(devicePath, O_RDWR | O_NONBLOCK);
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

        // Build event code remapping table based on connection type
        MapEvents();
    }

    // =========================================================================
    // Destructor — stop capture, clean up force feedback, free evdev
    // =========================================================================
    EvdevGamepadCapture::~EvdevGamepadCapture()
    {
        StopCapture();
        if (m_FfId >= 0 && m_Fd >= 0)
        {
            ioctl(m_Fd, EVIOCRMFF, m_FfId);
        }
        if (m_pDev) libevdev_free(m_pDev);
        if (m_Fd >= 0) close(m_Fd);
    }

    // =========================================================================
    // MapEvents — build event code remapping table
    // AMD: mapEvents() sets up m_eventMap with identity mapping, then
    // overrides for USB (swap ABS_RY↔ABS_RZ, ABS_RX↔ABS_Z, etc.)
    // and Bluetooth (axis shift 32768/32767)
    // =========================================================================
    void EvdevGamepadCapture::MapEvents()
    {
        // Default identity mapping for all button and axis codes
        m_EventMap[BTN_THUMBL]  = BTN_THUMBL;
        m_EventMap[BTN_THUMBR]  = BTN_THUMBR;
        m_EventMap[BTN_MODE]    = BTN_MODE;
        m_EventMap[BTN_START]   = BTN_START;
        m_EventMap[BTN_SELECT]  = BTN_SELECT;
        m_EventMap[BTN_TL]      = BTN_TL;
        m_EventMap[BTN_TR]      = BTN_TR;
        m_EventMap[BTN_A]       = BTN_A;
        m_EventMap[BTN_B]       = BTN_B;
        m_EventMap[BTN_X]       = BTN_X;
        m_EventMap[BTN_Y]       = BTN_Y;
        m_EventMap[ABS_X]       = ABS_X;
        m_EventMap[ABS_Y]       = ABS_Y;
        m_EventMap[ABS_HAT0X]   = ABS_HAT0X;
        m_EventMap[ABS_HAT0Y]   = ABS_HAT0Y;
        m_EventMap[ABS_GAS]     = ABS_GAS;
        m_EventMap[ABS_BRAKE]   = ABS_BRAKE;
        m_EventMap[ABS_Z]       = ABS_Z;
        m_EventMap[ABS_RZ]      = ABS_RZ;
        m_EventMap[ABS_RY]      = ABS_RY;
        m_EventMap[ABS_RX]      = ABS_RX;

        // Connection-type-specific remapping
        // AMD: USB controllers report axes differently than Bluetooth
        switch (m_ConnectionType)
        {
        case ConnectionType::USB:
            m_xAxisShift = 0;
            m_yAxisShift = 0;
            // USB Xbox controllers swap right stick and trigger axes
            m_EventMap[ABS_RY] = ABS_RZ;
            m_EventMap[ABS_RX] = ABS_Z;
            m_EventMap[ABS_Z]  = ABS_BRAKE;
            m_EventMap[ABS_RZ] = ABS_GAS;
            break;
        case ConnectionType::BLUETOOTH:
            // Bluetooth controllers report axes with unsigned offset
            m_xAxisShift = 32768;
            m_yAxisShift = 32767;
            break;
        default:
            m_xAxisShift = 0;
            m_yAxisShift = 0;
            break;
        }
    }

    // =========================================================================
    // Update — called from sensor thread
    // AMD: Update() is the main event processing loop
    // =========================================================================
    void EvdevGamepadCapture::Update() {}

    // =========================================================================
    // UpdateSensors — called from sensor polling thread (4ms interval)
    // AMD: UpdateSensors() calls Update()
    // =========================================================================
    void EvdevGamepadCapture::UpdateSensors()
    {
        if (m_pDev == nullptr) return;
        ProcessEvents();
    }

    // =========================================================================
    // StartCapture / StopCapture — manage capture thread
    // =========================================================================
    void EvdevGamepadCapture::StartCapture()
    {
        if (m_Fd < 0 || m_bRunning.load()) return;
        m_bRunning.store(true);
        m_CaptureThread = std::thread(&EvdevGamepadCapture::CaptureThreadFunc, this);
    }

    void EvdevGamepadCapture::StopCapture()
    {
        m_bRunning.store(false);
        if (m_CaptureThread.joinable()) m_CaptureThread.join();
    }

    // =========================================================================
    // CaptureThreadFunc — background thread for continuous event reading
    // =========================================================================
    void EvdevGamepadCapture::CaptureThreadFunc()
    {
        while (m_bRunning.load())
        {
            int result = ProcessEvents();
            if (result == -ENODEV)
            {
                // Device disconnected — stop capture
                m_bRunning.store(false);
                break;
            }
            // Brief sleep when no events available
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    // =========================================================================
    // ProcessEvents — read and dispatch all pending evdev events
    // AMD: Update() with ControlState tracking and ENODEV handling
    // Returns 0 on success, -ENODEV if device disconnected
    // =========================================================================
    int EvdevGamepadCapture::ProcessEvents()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        struct input_event event;
        ControlState state = m_State;
        int eventResult = 0;

        while ((eventResult = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_NORMAL, &event))
                == LIBEVDEV_READ_STATUS_SUCCESS)
        {
            // ---- Button events (EV_KEY) ----
            // AMD: checks m_eventMap[event.code] range BTN_GAMEPAD..BTN_THUMBR
            if (event.type == EV_KEY)
            {
                int mappedCode = event.code;
                auto it = m_EventMap.find(event.code);
                if (it != m_EventMap.end()) mappedCode = it->second;

                bool pressed = (event.value != 0);
                const char* subID = nullptr;

                switch (mappedCode)
                {
                case BTN_THUMBL:  subID = DEVICE_CTRL_JOYSTICK_LEFT_CLICK; break;
                case BTN_THUMBR:  subID = DEVICE_CTRL_JOYSTICK_RIGHT_CLICK; break;
                case BTN_MODE:    subID = DEVICE_CTRL_MODE_CLICK; break;
                case BTN_START:   subID = DEVICE_CTRL_SYSTEM_CLICK; break;
                case BTN_SELECT:  subID = DEVICE_CTRL_APPMENU_CLICK; break;
                case BTN_TL:      subID = DEVICE_CTRL_GRIP_LEFT_CLICK; break;
                case BTN_TR:      subID = DEVICE_CTRL_GRIP_RIGHT_CLICK; break;
                case BTN_A:       subID = DEVICE_CTRL_A_CLICK; break;
                case BTN_B:       subID = DEVICE_CTRL_B_CLICK; break;
                case BTN_X:       subID = DEVICE_CTRL_X_CLICK; break;
                case BTN_Y:       subID = DEVICE_CTRL_Y_CLICK; break;
                // BTN_SOUTH/EAST/WEST/NORTH are aliases for BTN_A/B/X/Y
                // on most kernels, so we skip them to avoid duplicate case errors
                default: continue;
                }

                if (subID != nullptr)
                {
                    // Update button mask for IsButtonDown queries
                    int bitIndex = mappedCode - BTN_GAMEPAD;
                    if (bitIndex >= 0 && bitIndex < 32)
                    {
                        if (pressed) m_ButtonMask |= (1u << bitIndex);
                        else         m_ButtonMask &= ~(1u << bitIndex);
                    }

                    CtlEvent ev;
                    ev.value = pressed;
                    FireEvent(subID, ev);
                }
            }
            // ---- Axis events (EV_ABS) ----
            // AMD: checks m_eventMap[event.code] range ABS_X..ABS_HAT0Y
            else if (event.type == EV_ABS)
            {
                int mappedCode = event.code;
                auto it = m_EventMap.find(event.code);
                if (it != m_EventMap.end()) mappedCode = it->second;

                switch (mappedCode)
                {
                case ABS_GAS:
                {
                    // Right trigger (0-255 range)
                    float val = static_cast<float>(event.value) / 255.0f;
                    m_RightTrigger = val;
                    CtlEvent ev;
                    ev.value = val;
                    FireEvent(DEVICE_CTRL_TRIGGER_RIGHT_VALUE, ev);
                    break;
                }
                case ABS_BRAKE:
                {
                    // Left trigger (0-255 range)
                    float val = static_cast<float>(event.value) / 255.0f;
                    m_LeftTrigger = val;
                    CtlEvent ev;
                    ev.value = val;
                    FireEvent(DEVICE_CTRL_TRIGGER_LEFT_VALUE, ev);
                    break;
                }
                case ABS_X:
                {
                    // Left stick X — send paired with current Y
                    // AMD: (event.value - m_xAxisShift) / 32767.f
                    float x = static_cast<float>(event.value - m_xAxisShift) / 32767.0f;
                    float y = static_cast<float>(m_yAxisShift - m_State.absY) / 32767.0f;
                    m_LeftStickX = x;
                    m_LeftStickY = y;
                    CtlEvent ev;
                    ev.value = Float2D{x, y};
                    FireEvent(DEVICE_CTRL_JOYSTICK_LEFT_VALUE, ev);
                    state.absX = event.value;
                    state.updated = true;
                    break;
                }
                case ABS_Y:
                {
                    // Left stick Y — send paired with current X
                    // AMD: Y is inverted: (m_yAxisShift - event.value) / 32767.f
                    float x = static_cast<float>(m_State.absX - m_xAxisShift) / 32767.0f;
                    float y = static_cast<float>(m_yAxisShift - event.value) / 32767.0f;
                    m_LeftStickX = x;
                    m_LeftStickY = y;
                    CtlEvent ev;
                    ev.value = Float2D{x, y};
                    FireEvent(DEVICE_CTRL_JOYSTICK_LEFT_VALUE, ev);
                    state.absY = event.value;
                    state.updated = true;
                    break;
                }
                case ABS_Z:
                {
                    // Right stick X (after USB remapping)
                    float x = static_cast<float>(event.value - m_xAxisShift) / 32767.0f;
                    float y = static_cast<float>(m_yAxisShift - m_State.absRZ) / 32767.0f;
                    m_RightStickX = x;
                    m_RightStickY = y;
                    CtlEvent ev;
                    ev.value = Float2D{x, y};
                    FireEvent(DEVICE_CTRL_JOYSTICK_RIGHT_VALUE, ev);
                    state.absZ = event.value;
                    state.updated = true;
                    break;
                }
                case ABS_RZ:
                {
                    // Right stick Y (after USB remapping)
                    float x = static_cast<float>(m_State.absZ - m_xAxisShift) / 32767.0f;
                    float y = static_cast<float>(m_yAxisShift - event.value) / 32767.0f;
                    m_RightStickX = x;
                    m_RightStickY = y;
                    CtlEvent ev;
                    ev.value = Float2D{x, y};
                    FireEvent(DEVICE_CTRL_JOYSTICK_RIGHT_VALUE, ev);
                    state.absRZ = event.value;
                    state.updated = true;
                    break;
                }
                case ABS_RX:
                {
                    // Alternate right stick X (non-remapped path)
                    if (m_ConnectionType == ConnectionType::UNKNOWN)
                    {
                        float norm = NormalizeAxis(event.value, event.code);
                        m_RightStickX = norm;
                        CtlEvent ev;
                        ev.value = Float2D{m_RightStickX, m_RightStickY};
                        FireEvent(DEVICE_CTRL_JOYSTICK_RIGHT_VALUE, ev);
                    }
                    break;
                }
                case ABS_RY:
                {
                    // Alternate right stick Y (non-remapped path)
                    if (m_ConnectionType == ConnectionType::UNKNOWN)
                    {
                        float norm = NormalizeAxis(event.value, event.code);
                        m_RightStickY = norm;
                        CtlEvent ev;
                        ev.value = Float2D{m_RightStickX, m_RightStickY};
                        FireEvent(DEVICE_CTRL_JOYSTICK_RIGHT_VALUE, ev);
                    }
                    break;
                }
                case ABS_HAT0X:
                {
                    // D-pad horizontal
                    // AMD: tracks previous hat state to send correct release event
                    const char* subID = nullptr;
                    if (event.value < 0)
                    {
                        subID = DEVICE_CTRL_DPAD_LEFT_CLICK;
                    }
                    else if (event.value > 0)
                    {
                        subID = DEVICE_CTRL_DPAD_RIGHT_CLICK;
                    }
                    else
                    {
                        // Released — send release for whichever direction was active
                        if (m_State.hat0x < 0)
                            subID = DEVICE_CTRL_DPAD_LEFT_CLICK;
                        else
                            subID = DEVICE_CTRL_DPAD_RIGHT_CLICK;
                    }

                    CtlEvent ev;
                    ev.value = (event.value != 0);
                    FireEvent(subID, ev);
                    state.hat0x = event.value;
                    state.updated = true;
                    break;
                }
                case ABS_HAT0Y:
                {
                    // D-pad vertical
                    const char* subID = nullptr;
                    if (event.value < 0)
                    {
                        subID = DEVICE_CTRL_DPAD_UP_CLICK;
                    }
                    else if (event.value > 0)
                    {
                        subID = DEVICE_CTRL_DPAD_DOWN_CLICK;
                    }
                    else
                    {
                        if (m_State.hat0y < 0)
                            subID = DEVICE_CTRL_DPAD_UP_CLICK;
                        else
                            subID = DEVICE_CTRL_DPAD_DOWN_CLICK;
                    }

                    CtlEvent ev;
                    ev.value = (event.value != 0);
                    FireEvent(subID, ev);
                    state.hat0y = event.value;
                    state.updated = true;
                    break;
                }
                default:
                    break;
                }
            }
            // ---- Sync events ----
            else if (event.type == EV_SYN && event.code == SYN_DROPPED)
            {
                // Re-sync: drain all events
                int rc = LIBEVDEV_READ_STATUS_SYNC;
                while (rc == LIBEVDEV_READ_STATUS_SYNC)
                    rc = libevdev_next_event(m_pDev, LIBEVDEV_READ_FLAG_SYNC, &event);
            }
        }

        // Commit state if any axis was updated
        if (state.updated)
        {
            m_State = state;
        }

        // AMD: ENODEV means device was disconnected
        if (eventResult == -ENODEV)
        {
            return -ENODEV;
        }

        return 0;
    }

    // =========================================================================
    // NormalizeAxis — normalize raw axis value using libevdev absinfo
    // Used for UNKNOWN connection type (generic normalization)
    // =========================================================================
    float EvdevGamepadCapture::NormalizeAxis(int value, int axisCode) const
    {
        if (m_pDev == nullptr) return 0.0f;
        const struct input_absinfo* info = libevdev_get_abs_info(m_pDev, axisCode);
        if (info == nullptr) return 0.0f;
        float range = static_cast<float>(info->maximum - info->minimum);
        if (range <= 0.0f) return 0.0f;
        return (static_cast<float>(value - info->minimum) / range) * 2.0f - 1.0f;
    }

    // =========================================================================
    // ProcessInputEvent — handle haptic feedback from server
    // AMD: receives DEVICE_CTRL_HAPTIC_STATE Float2D(left, right)
    // =========================================================================
    bool EvdevGamepadCapture::ProcessInputEvent(const char* eventID, const CtlEvent& event)
    {
        if (std::strcmp(eventID, DEVICE_CTRL_HAPTIC_STATE) == 0)
        {
            if (auto* f2d = std::get_if<Float2D>(&event.value))
            {
                UploadForceFeedback(f2d->x, f2d->y);
                return true;
            }
        }
        return false;
    }

    // =========================================================================
    // OnConnectionEstablished — notify transport of device connection
    // AMD: sends SendDeviceConnected(GetID(), GetType(), m_Description)
    // =========================================================================
    void EvdevGamepadCapture::OnConnectionEstablished()
    {
        if (m_pControllerManager != nullptr)
        {
            auto pTransport = m_pControllerManager->GetClientTransport();
            if (pTransport != nullptr)
            {
                pTransport->SendDeviceConnected(GetID(),
                    static_cast<nsdk::NCtlDeviceType>(GetType()), m_Description.c_str());
            }
        }
    }

    // =========================================================================
    // OnConnectionTerminated — notify transport of device disconnection
    // AMD: sends SendDeviceDisconnected(GetID())
    // =========================================================================
    void EvdevGamepadCapture::OnConnectionTerminated()
    {
        if (m_pControllerManager != nullptr)
        {
            auto pTransport = m_pControllerManager->GetClientTransport();
            if (pTransport != nullptr)
            {
                pTransport->SendDeviceDisconnected(GetID());
            }
        }
    }

    // =========================================================================
    // UploadForceFeedback — upload and play rumble effect
    // AMD: removes old effect, creates new FF_RUMBLE, writes EV_FF play event
    // =========================================================================
    void EvdevGamepadCapture::UploadForceFeedback(float leftMotor, float rightMotor)
    {
        if (m_Fd < 0) return;

        int fd = libevdev_get_fd(m_pDev);
        if (fd < 0) fd = m_Fd;

        // Remove previous effect if active
        if (m_FfId >= 0)
        {
            ioctl(fd, EVIOCRMFF, m_FfId);
            m_FfId = -1;
        }

        struct ff_effect effect = {};
        effect.type = FF_RUMBLE;
        effect.id = m_FfId;
        effect.replay.length = 1000;
        effect.replay.delay = 0;
        effect.u.rumble.strong_magnitude = static_cast<uint16_t>(leftMotor * 65535.0f);
        effect.u.rumble.weak_magnitude = static_cast<uint16_t>(rightMotor * 65535.0f);

        if (ioctl(fd, EVIOCSFF, &effect) < 0)
        {
            return;
        }

        struct input_event play = {};
        play.type = EV_FF;
        play.code = static_cast<uint16_t>(effect.id);
        play.value = 1;

        if (write(fd, &play, sizeof(play)) >= 0)
        {
            m_FfId = effect.id;
        }
    }

    // =========================================================================
    // Accessors
    // =========================================================================
    Float2D EvdevGamepadCapture::GetLeftStick() const { return {m_LeftStickX, m_LeftStickY}; }
    Float2D EvdevGamepadCapture::GetRightStick() const { return {m_RightStickX, m_RightStickY}; }
    float EvdevGamepadCapture::GetLeftTrigger() const { return m_LeftTrigger; }
    float EvdevGamepadCapture::GetRightTrigger() const { return m_RightTrigger; }
    bool EvdevGamepadCapture::IsButtonDown(int button) const { return (m_ButtonMask & (1u << button)) != 0; }

} // namespace nsdk::ctls

#endif // __linux__ && !__ANDROID__
