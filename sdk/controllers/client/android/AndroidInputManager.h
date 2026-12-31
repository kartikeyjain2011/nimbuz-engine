/*
 * NimbusStream SDK — Android Input Manager (Client)
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include "../ControllerManager.h"
#include "AndroidTouchCapture.h"
#include "AndroidGamepadCapture.h"
#include "AndroidKeyboardCapture.h"
#include "AndroidSensorCapture.h"

namespace nsdk::ctls
{
    class AndroidInputManager
    {
    public:
        AndroidInputManager(ControllerManager::Ptr pManager, int32_t viewW, int32_t viewH);
        ~AndroidInputManager();

        void Initialize();
        void Shutdown();

        void ProcessTouchEvent(int32_t action, int64_t time, int32_t count,
                               const int32_t* ids, const float* xs, const float* ys);
        void ProcessKeyEvent(int keyCode, int action);
        void ProcessGenericMotionEvent(int axis, float value);

    private:
        ControllerManager::Ptr                      m_pManager;
        int32_t m_ViewW, m_ViewH;
        std::shared_ptr<AndroidTouchCapture>        m_pTouch;
        std::shared_ptr<AndroidGamepadCapture>      m_pGamepad;
        std::shared_ptr<AndroidKeyboardCapture>     m_pKeyboard;
        std::shared_ptr<AndroidSensorCapture>       m_pSensor;
    };

} // namespace nsdk::ctls

#endif
