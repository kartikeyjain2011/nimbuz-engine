/*
 * NimbusStream SDK — Android Input Manager Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "AndroidInputManager.h"

namespace nsdk::ctls
{
    AndroidInputManager::AndroidInputManager(ControllerManager::Ptr pManager, int32_t viewW, int32_t viewH)
        : m_pManager(pManager), m_ViewW(viewW), m_ViewH(viewH) {}

    AndroidInputManager::~AndroidInputManager() { Shutdown(); }

    void AndroidInputManager::Initialize()
    {
        m_pTouch = std::make_shared<AndroidTouchCapture>(m_pManager, m_ViewW, m_ViewH);
        m_pManager->AddController(m_pTouch);

        m_pGamepad = std::make_shared<AndroidGamepadCapture>(m_pManager, 0);
        m_pManager->AddController(m_pGamepad);

        m_pKeyboard = std::make_shared<AndroidKeyboardCapture>(m_pManager);
        m_pManager->AddController(m_pKeyboard);

        m_pSensor = std::make_shared<AndroidSensorCapture>(m_pManager);
        m_pManager->AddController(m_pSensor);
        m_pSensor->StartCapture();
    }

    void AndroidInputManager::Shutdown()
    {
        if (m_pSensor) { m_pSensor->StopCapture(); m_pManager->RemoveController(m_pSensor); m_pSensor.reset(); }
        if (m_pTouch) { m_pManager->RemoveController(m_pTouch); m_pTouch.reset(); }
        if (m_pGamepad) { m_pManager->RemoveController(m_pGamepad); m_pGamepad.reset(); }
        if (m_pKeyboard) { m_pManager->RemoveController(m_pKeyboard); m_pKeyboard.reset(); }
    }

    void AndroidInputManager::ProcessTouchEvent(int32_t action, int64_t time, int32_t count,
        const int32_t* ids, const float* xs, const float* ys)
    {
        if (m_pTouch) m_pTouch->ProcessTouchEvent(action, time, count, ids, xs, ys);
    }

    void AndroidInputManager::ProcessKeyEvent(int keyCode, int action)
    {
        if (m_pKeyboard) m_pKeyboard->ProcessKeyEvent(keyCode, action);
        if (m_pGamepad) m_pGamepad->ProcessKeyEvent(keyCode, action);
    }

    void AndroidInputManager::ProcessGenericMotionEvent(int axis, float value)
    {
        if (m_pGamepad) m_pGamepad->ProcessGenericMotionEvent(axis, value);
    }

} // namespace nsdk::ctls

#endif
