/*
 * NimbusStream SDK — Client Controller Manager
 * AMD ref: controllers/client/ControllerManager.h (ssdk::ctls::ControllerManager)
 * Namespace: nsdk::ctls
 *
 * Aggregates all client-side input controllers. Dispatches window messages
 * to controllers, sends events through the transport, and manages a sensor
 * polling thread for continuous-update devices (gyroscope, accelerometer).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBase.h"
#include "MouseCursor.h"
#include "../../transports/transport-common/ClientTransport.h"

#include <vector>
#include <mutex>
#include <thread>
#include <atomic>

namespace nsdk::ctls
{
    class ControllerManager
        : public nsdk::transport_common::ClientTransport::InputControllerCallback
    {
    public:
        using Ptr = std::shared_ptr<ControllerManager>;

        ControllerManager();
        virtual ~ControllerManager();

        void AddController(ControllerBase::Ptr pController);
        bool RemoveController(ControllerBase::Ptr pController);

        void SetClientTransport(nsdk::transport_common::ClientTransport::Ptr pTransport);
        nsdk::transport_common::ClientTransport::Ptr GetClientTransport() const { return m_pClientTransport; }

        void SetCursor(MouseCursor::Ptr pCursor);
        MouseCursor::Ptr GetCursor() const { return m_pCursor; }

        void SendControllerEvent(const char* id, const CtlEvent& event);

        // Window message dispatch (AMD: ProcessMessage)
        bool ProcessMessage(const void* pMsg);
#if defined(__linux__) && !defined(__ANDROID__)
        bool ProcessExtMessage(const void* pMsg);
#endif

        // InputControllerCallback interface
        void OnControllerEnabled(const char* deviceID, nsdk::transport_common::ControllerType type) override;
        void OnControllerDisabled(const char* deviceID) override;
        void OnControllerInputEvent(const char* controlID, const nsdk::NVariant& event) override;

        void Start();
        void Stop();

        void OnConnectionEstablished();
        void OnConnectionTerminated();
        void OnSensorsUpdate();
        void ReleaseModifiers();
        void TerminateControllers();

    private:
        void SensorThreadFunc();

        mutable std::recursive_mutex                              m_Guard;
        std::vector<ControllerBase::Ptr>                m_Controllers;
        MouseCursor::Ptr                                m_pCursor;
        nsdk::transport_common::ClientTransport::Ptr    m_pClientTransport;
        std::thread                                     m_SensorThread;
        std::atomic<bool>                               m_bSensorRunning{false};
        std::atomic<bool>                               m_bConnectionEstablished{false};
    };

} // namespace nsdk::ctls
