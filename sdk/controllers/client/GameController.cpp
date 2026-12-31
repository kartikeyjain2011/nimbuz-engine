/*
 * NimbusStream SDK — Abstract Game Controller Implementation
 * AMD ref: controllers/client/GameController.h (dispatch header)
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "GameController.h"
#include "ControllerManager.h"

namespace nsdk::ctls
{
    GameControllerBase::GameControllerBase(ControllerManagerPtr pControllerManager, int32_t index)
        : ControllerBase(pControllerManager)
        , m_Index(index)
    {
        m_ID = std::string(DEVICE_GAME_CONTROLLER) + std::string(1, static_cast<char>('0' + index));
        m_Description = "Game Controller " + std::to_string(index);
    }

    GameControllerBase::~GameControllerBase() = default;

    void GameControllerBase::FireEvent(const char* subID, CtlEvent& ev)
    {
        std::string eventID = std::string(m_ID) + subID;
        if (m_pControllerManager)
            m_pControllerManager->SendControllerEvent(eventID.c_str(), ev);
    }

} // namespace nsdk::ctls
