/*
 * NimbusStream SDK — Android Sensor Capture Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "AndroidSensorCapture.h"
#include "../ControllerManager.h"

namespace nsdk::ctls
{
    static constexpr int SENSOR_LOOPER_ID = 3;
    static constexpr int SENSOR_RATE_US = 16667; // ~60 Hz

    AndroidSensorCapture::AndroidSensorCapture(ControllerManagerPtr pControllerManager)
        : ControllerBase(pControllerManager)
    {
        m_ID = "/sensor";
        m_Description = "Android Sensors";
        m_pSensorManager = ASensorManager_getInstance();
    }

    AndroidSensorCapture::~AndroidSensorCapture()
    {
        StopCapture();
    }

    void AndroidSensorCapture::StartCapture()
    {
        if (!m_pSensorManager) return;

        m_pLooper = ALooper_forThread();
        if (!m_pLooper)
            m_pLooper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);

        m_pEventQueue = ASensorManager_createEventQueue(m_pSensorManager, m_pLooper,
            SENSOR_LOOPER_ID, nullptr, nullptr);
        if (!m_pEventQueue) return;

        m_pAccelerometer = ASensorManager_getDefaultSensor(m_pSensorManager, ASENSOR_TYPE_ACCELEROMETER);
        if (m_pAccelerometer)
            ASensorEventQueue_enableSensor(m_pEventQueue, m_pAccelerometer);

        m_pGyroscope = ASensorManager_getDefaultSensor(m_pSensorManager, ASENSOR_TYPE_GYROSCOPE);
        if (m_pGyroscope)
            ASensorEventQueue_enableSensor(m_pEventQueue, m_pGyroscope);

        if (m_pAccelerometer)
            ASensorEventQueue_setEventRate(m_pEventQueue, m_pAccelerometer, SENSOR_RATE_US);
        if (m_pGyroscope)
            ASensorEventQueue_setEventRate(m_pEventQueue, m_pGyroscope, SENSOR_RATE_US);
    }

    void AndroidSensorCapture::StopCapture()
    {
        if (m_pEventQueue)
        {
            if (m_pAccelerometer)
                ASensorEventQueue_disableSensor(m_pEventQueue, m_pAccelerometer);
            if (m_pGyroscope)
                ASensorEventQueue_disableSensor(m_pEventQueue, m_pGyroscope);
            ASensorManager_destroyEventQueue(m_pSensorManager, m_pEventQueue);
            m_pEventQueue = nullptr;
        }
    }

    void AndroidSensorCapture::UpdateSensors()
    {
        if (!m_pEventQueue) return;

        ASensorEvent event;
        while (ASensorEventQueue_getEvents(m_pEventQueue, &event, 1) > 0)
        {
            std::lock_guard<std::recursive_mutex> lock(m_DataMutex);
            if (event.type == ASENSOR_TYPE_ACCELEROMETER)
            {
                m_Accel = {event.acceleration.x, event.acceleration.y, event.acceleration.z};
            }
            else if (event.type == ASENSOR_TYPE_GYROSCOPE)
            {
                m_Gyro = {event.vector.x, event.vector.y, event.vector.z};
            }
        }
    }

    Float3D AndroidSensorCapture::GetAccelerometer() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_DataMutex);
        return m_Accel;
    }

    Float3D AndroidSensorCapture::GetGyroscope() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_DataMutex);
        return m_Gyro;
    }

} // namespace nsdk::ctls

#endif
