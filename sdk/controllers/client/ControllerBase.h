/*
 * NimbusStream SDK — Client Controller Base
 * AMD ref: controllers/client/ControllerBase.h (ssdk::ctls::ControllerBase)
 * Namespace: nsdk::ctls
 *
 * Abstract base class for all client-side input controllers.
 * Each controller captures input from a specific device type (mouse, keyboard,
 * gamepad, touch, sensor) and sends events through the transport layer.
 *
 * Includes ControllerConfig observer pattern for config-driven updates.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../ControllerTypes.h"
#include "../UserInput.h"

#include <string>
#include <vector>
#include <list>
#include <memory>
#include <mutex>

namespace nsdk::ctls
{
    class ControllerManager;
    using ControllerManagerPtr = std::shared_ptr<ControllerManager>;

    class ControllerBase;

    // =========================================================================
    // ControllerConfig — observer pattern for config-driven controller updates
    // AMD: ControllerConfig with Attach/Detach/Notify using observer list
    // =========================================================================
    class ControllerConfig
    {
    public:
        using Ptr = std::shared_ptr<ControllerConfig>;

        virtual ~ControllerConfig() = default;

        void Attach(ControllerBase* observer);
        void Detach(ControllerBase* observer);
        void Notify();

    protected:
        mutable std::recursive_mutex              m_Guard;
        std::list<ControllerBase*>      m_Observers;
    };

    using ControllerConfigPtr = std::shared_ptr<ControllerConfig>;

    // =========================================================================
    // ControllerBase — abstract base for all client-side input controllers
    // =========================================================================
    class ControllerBase
    {
    public:
        using Ptr = std::shared_ptr<ControllerBase>;

        explicit ControllerBase(ControllerManagerPtr pControllerManager);
        virtual ~ControllerBase();

        virtual const char*         GetID() const { return m_ID.c_str(); }
        virtual void                SetID(const char* id) { m_ID = id; }
        virtual CTRL_DEVICE_STATE   GetState() const { return CTRL_DEVICE_STATE::CONNECTED; }
        virtual CTRL_DEVICE_TYPE    GetType() const = 0;
        virtual void                Update() = 0;

        virtual bool ProcessInputEvent(const char* eventID, const CtlEvent& event);
        virtual void OnConnectionEstablished();
        virtual void OnConnectionTerminated();
        virtual void UpdateSensors() {}
        virtual void ReleaseModifiers() {}

        // Config observer pattern (AMD: SetConfig/GetConfig/OnConfigUpdated)
        void SetConfig(const ControllerConfigPtr& pConfig);
        ControllerConfigPtr GetConfig() const;
        virtual void OnConfigUpdated();

    protected:
        std::string             m_ID;
        std::string             m_Description;
        std::vector<std::string> m_EventIDs;
        ControllerManagerPtr    m_pControllerManager;

        // Config with observer pattern
        ControllerConfigPtr     m_pConfig;
        mutable std::recursive_mutex      m_GuardConfig;
    };

} // namespace nsdk::ctls
