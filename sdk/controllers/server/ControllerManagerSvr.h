/*
 * NimbusStream SDK — Server Controller Manager
 * AMD ref: controllers/server/ControllerManagerSvr.h (ssdk::ctls::svr::ControllerManager)
 * Namespace: nsdk::ctls::svr
 *
 * Manages server-side controllers. Routes input events from transport
 * to the correct controller by parsing device ID from the control ID string.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBaseSvr.h"
#include "ControllerAttachment.h"
#include "../../transports/transport-common/ServerTransport.h"

#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <cstdint>

namespace nsdk::ctls::svr
{
    class ControllerManager
        : public nsdk::transport_common::ServerTransport::InputControllerCallback
    {
    public:
        using Ptr = std::shared_ptr<ControllerManager>;

        ControllerManager();
        virtual ~ControllerManager();

        void AddController(ControllerBase::Ptr pController);
        bool RemoveController(ControllerBase::Ptr pController);

        void SetServerTransport(nsdk::transport_common::ServerTransport::Ptr pTransport);
        nsdk::transport_common::ServerTransport::Ptr GetServerTransport() const { return m_pServerTransport; }

        void SendControllerEvent(const char* id, const nsdk::ctls::CtlEvent* pEvent);

        // InputControllerCallback interface
        void OnControllerEnabled(nsdk::transport_common::SessionHandle session, const char* deviceID, nsdk::transport_common::ControllerType type) override;
        void OnControllerDisabled(nsdk::transport_common::SessionHandle session, const char* deviceID) override;
        void OnControllerInputEvent(nsdk::transport_common::SessionHandle session, const char* controlID, const nsdk::NCtlEvent& event) override;
        void OnTrackableDevicePoseChange(nsdk::transport_common::SessionHandle session, const char* deviceID, const nsdk::transport_common::Pose& pose) override;
        ControllerAttachmentResponse AttachGamepad(
            nsdk::transport_common::SessionHandle session,
            const ControllerAttachmentRequest& request) override;
        bool DetachGamepad(
            nsdk::transport_common::SessionHandle session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            bool legacy) override;
        ControllerAttachmentResponse KeepGamepadLeaseAlive(
            nsdk::transport_common::SessionHandle session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence) override;
        bool DispatchGamepadInput(
            nsdk::transport_common::SessionHandle session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            bool legacy,
            const char* eventID,
            const nsdk::NCtlEvent& event) override;
        bool DispatchGamepadAnalog(
            nsdk::transport_common::SessionHandle session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            const GamepadAnalogState& state) override;
        void ReleaseGamepadLeases(
            nsdk::transport_common::SessionHandle session) override;

        void SetGamepadAttachmentPolicy(const ControllerAttachmentPolicy& policy);

        void Start();
        void Stop();
        bool Started() const { return m_bStarted.load(); }

        // ── Server-side AFK / idle tracking (defense-in-depth) ────────────────
        // Grounded in how the big players define idle: NVIDIA GeForce NOW
        // auto-disconnects after ~8 min of inactivity; AWS AppStream 2.0 defines
        // idle as "no keyboard or mouse input" and notifies before disconnect.
        // m_LastInputNs is stamped only after accepted input is dispatched
        // (OnControllerInputEvent for mouse/keyboard/touch and
        // DispatchGamepadInput for leased gamepads), so an AFK watchdog can
        // reclaim the GPU seat based on input the server ACTUALLY injected,
        // independent of a browser heartbeat a broken/tampered client could
        // drop or spoof. Returns 0 from GetLastInputTimeNs() until first input.
        uint64_t GetLastInputTimeNs() const noexcept { return m_LastInputNs.load(std::memory_order_relaxed); }
        bool     HasReceivedInput() const noexcept { return m_LastInputNs.load(std::memory_order_relaxed) != 0; }
        /// Milliseconds since the last well-formed client input. Returns 0 when no
        /// input has been received yet (caller should treat "no input ever" using
        /// HasReceivedInput()/session-activation time, not as instantly-idle).
        uint64_t MillisSinceLastInput() const noexcept;

        void OnConnectionEstablished();
        void OnConnectionTerminated();
        void TerminateControllers();

    private:
        void UpdateThreadFunc();
        int  GetExpectedEventDataType(const char* controlID) const;
        int  FindTypeByID(const std::string& id) const;
        /// Monotonic steady-clock nanoseconds (never wall-clock — AFK is a duration).
        static uint64_t NowNs() noexcept;

        mutable std::recursive_mutex                                  m_Guard;
        std::vector<ControllerBase::Ptr>                    m_Controllers;
        nsdk::transport_common::ServerTransport::Ptr        m_pServerTransport;
        std::thread                                         m_UpdateThread;
        std::atomic<bool>                                   m_bStarted{false};
        std::atomic<bool>                                   m_bUpdateRunning{false};
        // Last well-formed client input, monotonic steady-clock ns. 0 = no input yet.
        std::atomic<uint64_t>                               m_LastInputNs{0};
        GamepadSlotLeaseManager                             m_gamepadLeases;
    };

} // namespace nsdk::ctls::svr
