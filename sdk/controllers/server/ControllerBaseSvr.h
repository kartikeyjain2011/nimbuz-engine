/*
 * NimbusStream SDK — Server Controller Base
 * AMD ref: controllers/server/ControllerBaseSvr.h (ssdk::ctls::svr::ControllerBase)
 * Namespace: nsdk::ctls::svr
 *
 * Base class for all server-side input controllers. Receives input events
 * from the transport layer and injects them into the host OS.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../ControllerTypes.h"
#include "../UserInput.h"

#include <string>
#include <memory>

namespace nsdk::ctls::svr
{
    class ControllerManager;
    using ControllerManagerPtr = std::shared_ptr<ControllerManager>;

    class ControllerBase
    {
    public:
        using Ptr = std::shared_ptr<ControllerBase>;

        explicit ControllerBase(ControllerManagerPtr pControllerManager);
        virtual ~ControllerBase() = default;

        virtual const char*         GetID() const { return m_ID.c_str(); }
        virtual CTRL_DEVICE_TYPE    GetType() const { return CTRL_DEVICE_TYPE::UNKNOWN; }
        virtual CTRL_DEVICE_STATE   GetState() const { return m_eState; }
        virtual void                Update() {}

        virtual void ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event);
        virtual void OnConnectionEstablished();
        virtual void OnConnectionTerminated();

    protected:
        CTRL_DEVICE_STATE       m_eState;
        std::string             m_ID;
        ControllerManagerPtr    m_pControllerManager;
    };

} // namespace nsdk::ctls::svr
