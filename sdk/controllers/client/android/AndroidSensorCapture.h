/*
 * NimbusStream SDK — Android Sensor Capture (Client)
 * AMD ref: (NimbusStream addition — no AMD equivalent)
 * Namespace: nsdk::ctls
 *
 * Captures accelerometer and gyroscope data via ASensorManager.
 * Sends sensor events for motion-based input.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include "../ControllerBase.h"
#include <android/sensor.h>
#include <android/looper.h>

namespace nsdk::ctls
{
    class AndroidSensorCapture : public ControllerBase
    {
    public:
        explicit AndroidSensorCapture(ControllerManagerPtr pControllerManager);
        virtual ~AndroidSensorCapture();

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::SENSOR; }
        void Update() override {}
        void UpdateSensors() override;

        void StartCapture();
        void StopCapture();

        Float3D GetAccelerometer() const;
        Float3D GetGyroscope() const;

    private:
        ASensorManager*     m_pSensorManager = nullptr;
        ASensorEventQueue*  m_pEventQueue = nullptr;
        const ASensor*      m_pAccelerometer = nullptr;
        const ASensor*      m_pGyroscope = nullptr;
        ALooper*            m_pLooper = nullptr;

        Float3D m_Accel = {};
        Float3D m_Gyro = {};
        mutable std::recursive_mutex m_DataMutex;
    };

} // namespace nsdk::ctls

#endif
