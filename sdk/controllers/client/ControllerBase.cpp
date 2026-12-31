/*
 * NimbusStream SDK — Client Controller Base Implementation
 * AMD ref: controllers/client/ControllerBase.cpp
 * Namespace: nsdk::ctls
 *
 * Full implementation with:
 *   - ControllerConfig observer pattern (SetConfig/GetConfig, OnConfigUpdated,
 *     Attach/Detach/Notify)
 *   - Destructor detaching from config
 *   - OnConnectionEstablished/Terminated sending device connected/disconnected
 *   - ControllerConfig class with Attach/Detach/Notify methods using observer list
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ControllerBase.h"
#include "ControllerManager.h"

namespace nsdk::ctls
{
    // =========================================================================
    // ControllerBase
    // =========================================================================

    ControllerBase::ControllerBase(ControllerManagerPtr pControllerManager)
        : m_pControllerManager(pControllerManager)
    {
    }

    // AMD: destructor detaches from config to prevent dangling observer
    ControllerBase::~ControllerBase()
    {
        if (m_pConfig != nullptr)
        {
            m_pConfig->Detach(this);
        }
    }

    bool ControllerBase::ProcessInputEvent(const char* /*eventID*/, const CtlEvent& /*event*/)
    {
        return false;
    }

    // =========================================================================
    // OnConnectionEstablished — notify transport of device connection
    // AMD: sends SendDeviceConnected(GetID(), GetType(), m_Description)
    // =========================================================================
    void ControllerBase::OnConnectionEstablished()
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
    void ControllerBase::OnConnectionTerminated()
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
    // SetConfig — attach to a new config, detach from old
    // AMD: SetConfig with lock, detach old, attach new, notify
    // =========================================================================
    void ControllerBase::SetConfig(const ControllerConfigPtr& pConfig)
    {
        std::lock_guard<std::recursive_mutex> lock(m_GuardConfig);

        if (m_pConfig != nullptr)
        {
            m_pConfig->Detach(this);
            m_pConfig.reset();
        }
        if (pConfig != nullptr)
        {
            m_pConfig = pConfig;
            m_pConfig->Attach(this);
            m_pConfig->Notify();
        }
    }

    // =========================================================================
    // GetConfig — thread-safe config accessor
    // =========================================================================
    ControllerConfigPtr ControllerBase::GetConfig() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_GuardConfig);
        return m_pConfig;
    }

    // =========================================================================
    // OnConfigUpdated — called by config's Notify when config changes
    // AMD: calls Update() to apply new config values
    // =========================================================================
    void ControllerBase::OnConfigUpdated()
    {
        Update();
    }

    // =========================================================================
    // ControllerConfig — observer pattern implementation
    // AMD: ControllerConfig with Attach/Detach/Notify using observer list
    // =========================================================================

    void ControllerConfig::Attach(ControllerBase* observer)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Observers.push_back(observer);
    }

    void ControllerConfig::Detach(ControllerBase* observer)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Observers.remove(observer);
    }

    // Notifies all observers (controllers) that config has been updated
    // AMD: copies observer list under lock, then notifies outside lock
    // to avoid deadlock if OnConfigUpdated acquires other locks
    void ControllerConfig::Notify()
    {
        std::list<ControllerBase*> observers;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            observers = m_Observers;
        }

        for (auto* observer : observers)
        {
            if (observer != nullptr)
            {
                observer->OnConfigUpdated();
            }
        }
    }

} // namespace nsdk::ctls
