/*
 * NimbusStream SDK — Linux evdev Gamepad Capture (Client)
 * AMD ref: controllers/client/lnx/GameControllerLnx.h
 * Namespace: nsdk::ctls
 *
 * Opens joystick device via libevdev. Reads EV_ABS (axes) and EV_KEY (buttons).
 * Sends gamepad events. Handles force feedback via EV_FF.
 * Supports USB/Bluetooth connection types with axis remapping.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../GameController.h"
#include <libevdev-1.0/libevdev/libevdev.h>
#include <thread>
#include <atomic>
#include <unordered_map>

namespace nsdk::ctls
{
    class EvdevGamepadCapture : public GameControllerBase
    {
    public:
        // Connection type determines axis remapping and shift values
        enum class ConnectionType : int32_t
        {
            UNKNOWN   = 0,
            USB       = 1,
            BLUETOOTH = 2
        };

        EvdevGamepadCapture(ControllerManagerPtr pControllerManager, const char* devicePath,
                            int32_t index, ConnectionType connection = ConnectionType::UNKNOWN);
        virtual ~EvdevGamepadCapture();

        void Update() override;
        void UpdateSensors() override;
        void StartCapture();
        void StopCapture();

        bool ProcessInputEvent(const char* eventID, const CtlEvent& event) override;
        void OnConnectionEstablished() override;
        void OnConnectionTerminated() override;

        Float2D GetLeftStick() const override;
        Float2D GetRightStick() const override;
        float   GetLeftTrigger() const override;
        float   GetRightTrigger() const override;
        bool    IsButtonDown(int button) const override;

    private:
        // Axis state tracking (AMD: ControlState)
        struct ControlState
        {
            int32_t absX   = 0;
            int32_t absY   = 0;
            int32_t absZ   = 0;
            int32_t absRZ  = 0;
            int32_t hat0x  = 0;
            int32_t hat0y  = 0;
            bool    updated = false;
        };

        void CaptureThreadFunc();
        int  ProcessEvents();
        void MapEvents();
        float NormalizeAxis(int value, int axisCode) const;
        void UploadForceFeedback(float leftMotor, float rightMotor);

        std::string             m_DevicePath;
        struct libevdev*        m_pDev = nullptr;
        int                     m_Fd = -1;
        std::thread             m_CaptureThread;
        std::atomic<bool>       m_bRunning{false};
        int                     m_FfId = -1;

        // Connection type and axis remapping (AMD pattern)
        ConnectionType          m_ConnectionType;
        std::unordered_map<int, int> m_EventMap;
        int32_t                 m_xAxisShift = 0;
        int32_t                 m_yAxisShift = 0;

        // Axis state tracking
        ControlState            m_State{};

        float m_LeftStickX = 0.0f, m_LeftStickY = 0.0f;
        float m_RightStickX = 0.0f, m_RightStickY = 0.0f;
        float m_LeftTrigger = 0.0f, m_RightTrigger = 0.0f;
        uint32_t m_ButtonMask = 0;
    };

} // namespace nsdk::ctls

#endif // __linux__ && !__ANDROID__
