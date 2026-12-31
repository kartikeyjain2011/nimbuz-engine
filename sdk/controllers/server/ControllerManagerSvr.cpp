/*
 * NimbusStream SDK — Server Controller Manager Implementation
 * AMD ref: controllers/server/ControllerManagerSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Central manager for all server-side input controllers. Routes input
 * events from the transport layer to the correct controller by parsing
 * device ID from hierarchical control ID strings.
 *
 * AMD's ControllerManagerSvr has:
 *   - ControllerBase: base class with virtual ProcessInputEvent, Update,
 *     OnConnectionEstablished/Terminated
 *   - ControllerManager: owns vector of controllers, update thread
 *   - AddController/RemoveController with mutex protection
 *   - SetServerTransport for outbound events
 *   - SendControllerEvent: forward events to transport
 *   - OnControllerInputEvent: parse controlID → deviceID + eventID,
 *     find matching controller, dispatch ProcessInputEvent
 *   - GetExpectedEventDataType: type map for all known event IDs
 *     (mouse, keyboard, touchscreen, game controller, VR controller)
 *   - FindTypeByID: static lookup table mapping event sub-IDs to
 *     AMF_VARIANT_TYPE (bool, float, int64, float2D, float3D, interface)
 *   - UpdateThread: 1ms polling loop calling Update() on all controllers
 *   - Start/Stop: manage update thread + connection lifecycle
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ControllerManagerSvr.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <atomic>
#include <type_traits>

namespace nsdk::ctls::svr
{
    namespace
    {
        nsdk::ctls::CtlEvent ToControllerEvent(const nsdk::NCtlEvent& event)
        {
            nsdk::ctls::CtlEvent converted;
            std::visit([&converted](auto&& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, bool>)
                    converted.value = value;
                else if constexpr (std::is_same_v<T, int64_t>)
                    converted.value = value;
                else if constexpr (std::is_same_v<T, double>)
                    converted.value = static_cast<float>(value);
                else if constexpr (std::is_same_v<T, nsdk::NFloat2D>)
                    converted.value = Float2D{value.x, value.y};
                else if constexpr (std::is_same_v<T, nsdk::NFloat3D>)
                    converted.value = Float3D{value.x, value.y, value.z};
                else
                    converted.value = std::monostate{};
            }, event.value);
            converted.flags = event.flags;
            return converted;
        }
    }

    // =========================================================================
    // ControllerBase — server-side controller base class
    // =========================================================================

    ControllerBase::ControllerBase(ControllerManagerPtr pControllerManager)
        : m_pControllerManager(pControllerManager)
        , m_eState(CTRL_DEVICE_STATE::DISCONNECTED)
    {
    }

    void ControllerBase::ProcessInputEvent(const char*, const nsdk::ctls::CtlEvent&)
    {
        // Default: no-op. Subclasses override for specific device handling.
    }

    void ControllerBase::OnConnectionEstablished()
    {
        m_eState = CTRL_DEVICE_STATE::CONNECTED;
    }

    void ControllerBase::OnConnectionTerminated()
    {
        m_eState = CTRL_DEVICE_STATE::DISCONNECTED;
    }

    // =========================================================================
    // ControllerManager
    // =========================================================================

    ControllerManager::ControllerManager() = default;

    ControllerManager::~ControllerManager()
    {
        TerminateControllers();
    }

    // -------------------------------------------------------------------------
    // AFK / idle timing helpers (server-side input liveness)
    // -------------------------------------------------------------------------
    uint64_t ControllerManager::NowNs() noexcept
    {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

    uint64_t ControllerManager::MillisSinceLastInput() const noexcept
    {
        const uint64_t last = m_LastInputNs.load(std::memory_order_relaxed);
        if (last == 0) return 0; // no input yet — caller uses HasReceivedInput()
        const uint64_t now = NowNs();
        return now > last ? (now - last) / 1'000'000ULL : 0;
    }

    // -------------------------------------------------------------------------
    // AddController / RemoveController
    // -------------------------------------------------------------------------
    void ControllerManager::AddController(ControllerBase::Ptr pController)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (pController != nullptr)
        {
            m_Controllers.push_back(pController);
            if (auto* target = dynamic_cast<IGamepadSlotTarget*>(pController.get()))
                m_gamepadLeases.RegisterTarget(target);
        }
    }

    bool ControllerManager::RemoveController(ControllerBase::Ptr pController)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (auto it = m_Controllers.begin(); it != m_Controllers.end(); ++it)
        {
            if (*it == pController)
            {
                if (auto* target = dynamic_cast<IGamepadSlotTarget*>(pController.get()))
                    m_gamepadLeases.UnregisterTarget(target);
                m_Controllers.erase(it);
                return true;
            }
        }
        return false;
    }

    void ControllerManager::TerminateControllers()
    {
        Stop();
        m_gamepadLeases.ReleaseAll();
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Controllers.clear();
    }

    // -------------------------------------------------------------------------
    // Transport management
    // -------------------------------------------------------------------------
    void ControllerManager::SetServerTransport(nsdk::transport_common::ServerTransport::Ptr pTransport)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_pServerTransport = pTransport;
    }

    // -------------------------------------------------------------------------
    // SendControllerEvent — forward event to transport for client delivery
    // -------------------------------------------------------------------------
    void ControllerManager::SendControllerEvent(const char* id, const nsdk::ctls::CtlEvent* pEvent)
    {
        if (m_pServerTransport != nullptr && pEvent != nullptr)
        {
            nsdk::NCtlEvent nev;
            std::visit([&nev](auto&& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, bool>)
                    nev.value = v;
                else if constexpr (std::is_same_v<T, int64_t>)
                    nev.value = v;
                else if constexpr (std::is_same_v<T, float>)
                    nev.value = static_cast<double>(v);
                else if constexpr (std::is_same_v<T, Float2D>)
                    nev.value = nsdk::NFloat2D{v.x, v.y};
                else if constexpr (std::is_same_v<T, Float3D>)
                    nev.value = nsdk::NFloat3D{v.x, v.y, v.z};
                else
                    nev.value = std::monostate{};
            }, pEvent->value);
            nev.flags = pEvent->flags;
            m_pServerTransport->SendControllerEvent(id, &nev);
        }
    }

    // -------------------------------------------------------------------------
    // InputControllerCallback interface
    // -------------------------------------------------------------------------
    void ControllerManager::OnControllerEnabled(
        nsdk::transport_common::SessionHandle /*session*/,
        const char* /*deviceID*/,
        nsdk::transport_common::ControllerType /*type*/)
    {
        // Controller enable notification from transport
    }

    void ControllerManager::OnControllerDisabled(
        nsdk::transport_common::SessionHandle /*session*/,
        const char* /*deviceID*/)
    {
        // Controller disable notification from transport
    }

    void ControllerManager::OnTrackableDevicePoseChange(
        nsdk::transport_common::SessionHandle /*session*/,
        const char* /*deviceID*/,
        const nsdk::transport_common::Pose& /*pose*/)
    {
        // VR pose update from transport
    }

    ControllerAttachmentResponse ControllerManager::AttachGamepad(
        nsdk::transport_common::SessionHandle session,
        const ControllerAttachmentRequest& request)
    {
        const uint64_t startNs = NowNs();
        const ControllerAttachmentResponse response =
            m_gamepadLeases.Attach(session, request);
        std::cerr << "[ControllerManagerSvr] gamepad attach session=" << session
                  << " slot=" << static_cast<unsigned>(request.requestedSlot)
                  << " result=" << static_cast<unsigned>(response.result)
                  << " target=" << static_cast<unsigned>(response.target)
                  << " generation=" << response.generation
                  << " ms=" << (NowNs() - startNs) / 1'000'000ULL << "\n";
        return response;
    }

    bool ControllerManager::DetachGamepad(
        nsdk::transport_common::SessionHandle session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        bool legacy)
    {
        return m_gamepadLeases.Detach(session, slot, generation, sequence, legacy);
    }

    ControllerAttachmentResponse ControllerManager::KeepGamepadLeaseAlive(
        nsdk::transport_common::SessionHandle session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence)
    {
        return m_gamepadLeases.KeepAlive(session, slot, generation, sequence);
    }

    bool ControllerManager::DispatchGamepadInput(
        nsdk::transport_common::SessionHandle session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        bool legacy,
        const char* eventID,
        const nsdk::NCtlEvent& event)
    {
        // The WebRTC parser constructs a fully-qualified control ID
        // (/ctrlGameN/in/...), while GamepadSlotLeaseManager and the virtual
        // target deliberately accept only the per-controller event suffix
        // (/in/...). Passing the full ID made every leased input fail final
        // admission without advancing its sequence, so the first keepalive was
        // rejected as stale and the lease expired after eight seconds.
        if (!eventID || slot >= MAX_GAMEPAD_SLOTS)
            return false;

        const std::string deviceID =
            std::string(DEVICE_GAME_CONTROLLER) +
            std::string(1, static_cast<char>('0' + slot));
        const size_t deviceLength = deviceID.size();
        const size_t eventLength = std::strlen(eventID);
        if (eventLength <= deviceLength ||
            std::strncmp(eventID, deviceID.c_str(), deviceLength) != 0 ||
            eventID[deviceLength] != '/')
        {
            return false;
        }

        const nsdk::ctls::CtlEvent converted = ToControllerEvent(event);
        const bool dispatched = m_gamepadLeases.DispatchInput(
            session, slot, generation, sequence, legacy,
            eventID + deviceLength, converted);
        // A stick at rest still flickers. That must not keep an abandoned
        // session alive.
        const auto* stick = std::get_if<Float2D>(&converted.value);
        if (dispatched && (!stick ||
                           std::abs(stick->x) >= GAMEPAD_STICK_REST ||
                           std::abs(stick->y) >= GAMEPAD_STICK_REST))
            m_LastInputNs.store(NowNs(), std::memory_order_relaxed);
        return dispatched;
    }

    bool ControllerManager::DispatchGamepadAnalog(
        nsdk::transport_common::SessionHandle session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        const GamepadAnalogState& state)
    {
        bool playerMoved = false;
        const bool dispatched = m_gamepadLeases.DispatchAnalog(
            session, slot, generation, sequence, state, &playerMoved);
        if (dispatched && playerMoved)
            m_LastInputNs.store(NowNs(), std::memory_order_relaxed);
        return dispatched;
    }

    void ControllerManager::ReleaseGamepadLeases(
        nsdk::transport_common::SessionHandle session)
    {
        m_gamepadLeases.ReleaseSession(session);
    }

    void ControllerManager::SetGamepadAttachmentPolicy(
        const ControllerAttachmentPolicy& policy)
    {
        m_gamepadLeases.SetPolicy(policy);
    }

    // -------------------------------------------------------------------------
    // OnControllerInputEvent — main event routing
    // AMD parses controlID into deviceID + eventID:
    //   "/mouse/in/pos" → device="/mouse", event="/in/pos"
    //   "/ctrlGame0/in/joystickL/val" → device="/ctrlGame0", event="/in/joystickL/val"
    // Then finds the controller with matching device ID and dispatches.
    // -------------------------------------------------------------------------
    void ControllerManager::OnControllerInputEvent(
        nsdk::transport_common::SessionHandle session,
        const char* controlID,
        const nsdk::NCtlEvent& event)
    {
        if (!controlID) return;

        // Parse controlID: find second '/' to split device from event
        std::string ctrlID(controlID);
        std::string::size_type pos = ctrlID.find('/', 1);
        if (pos == std::string::npos) return;

        std::string deviceID = ctrlID.substr(0, pos);
        std::string deviceEv = ctrlID.substr(pos);

        const nsdk::ctls::CtlEvent cev = ToControllerEvent(event);

        // This legacy callback has no lease generation or sequence. It may
        // route gamepad input only to a lease explicitly created through the
        // documented legacy attachment policy, never to a globally shared slot.
        constexpr const char* gamepadPrefix = "/ctrlGame";
        constexpr size_t gamepadPrefixSize = 9;
        if (deviceID.size() == gamepadPrefixSize + 1 &&
            deviceID.compare(0, gamepadPrefixSize, gamepadPrefix) == 0 &&
            deviceID[gamepadPrefixSize] >= '0' &&
            deviceID[gamepadPrefixSize] < '0' + MAX_GAMEPAD_SLOTS)
        {
            const uint8_t slot = static_cast<uint8_t>(
                deviceID[gamepadPrefixSize] - '0');
            if (m_gamepadLeases.DispatchInput(
                    session, slot, 0, 0, true, deviceEv.c_str(), cev))
            {
                m_LastInputNs.store(NowNs(), std::memory_order_relaxed);
            }
            return;
        }

        // Find controller by device ID and dispatch
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // DIAGNOSTIC (input liveness): prove server-side routing. Logs the first
        // events and whether a matching injector was found for the deviceID. If
        // "no matching controller" appears, the injector device IDs don't match
        // the client controlIDs (e.g. "/mouse"); if no log appears at all, events
        // never reach the ControllerManager (transport/callback not wired).
        static std::atomic<uint64_t> s_evtCount{0};
        uint64_t en = s_evtCount.fetch_add(1);
        bool dispatched = false;
        for (auto& controller : m_Controllers)
        {
            if (controller != nullptr && std::string(controller->GetID()) == deviceID)
            {
                controller->ProcessInputEvent(deviceEv.c_str(), cev);
                dispatched = true;
                break;
            }
        }
        // Server-side AFK anchor: only accepted, dispatched input counts as
        // activity. Rejected or cross-session gamepad packets cannot keep a VM
        // alive merely by reaching the transport.
        if (dispatched)
            m_LastInputNs.store(NowNs(), std::memory_order_relaxed);
        if (en < 30 || (en % 240) == 0)
        {
            std::string ids;
            for (auto& c : m_Controllers) { if (c) { ids += c->GetID(); ids += " "; } }
            std::cerr << "[ControllerManagerSvr] evt#" << en << " ctrlID=" << controlID
                      << " device=" << deviceID << " dispatched=" << (dispatched ? 1 : 0)
                      << " registered=[" << ids << "] (" << m_Controllers.size() << ")\n";
        }
    }

    // -------------------------------------------------------------------------
    // GetExpectedEventDataType — type lookup for event validation
    // AMD has a static table mapping event sub-IDs to AMF_VARIANT_TYPE.
    // We return an index into EventValue variant for validation.
    // -------------------------------------------------------------------------
    int ControllerManager::GetExpectedEventDataType(const char* controlID) const
    {
        std::string ctrlID(controlID);
        auto pos = ctrlID.find('/', 1);
        if (pos == std::string::npos) return 0; // empty

        std::string deviceEv = ctrlID.substr(pos);
        return FindTypeByID(deviceEv);
    }

    // -------------------------------------------------------------------------
    // FindTypeByID — static type map for all known event IDs
    // AMD maps event sub-IDs to AMF_VARIANT_TYPE. We map to variant index:
    //   0=empty, 1=bool, 2=int64, 3=float, 4=Float2D, 5=Float3D, 6=Float4D
    // -------------------------------------------------------------------------
    int ControllerManager::FindTypeByID(const std::string& id) const
    {
        struct TypeEntry { const char* name; int type; };
        static const TypeEntry typeMap[] = {
            // VR controller
            { DEVICE_POSE,                      0 },  // empty (CtlPose)
            { DEVICE_BATTERY,                   3 },  // float
            { DEVICE_CTRL_TRIGGER_CLICK,        1 },  // bool
            { DEVICE_CTRL_TRIGGER_TOUCH,        1 },
            { DEVICE_CTRL_TRIGGER_VALUE,        3 },  // float
            { DEVICE_CTRL_SYSTEM_CLICK,         1 },
            { DEVICE_CTRL_APPMENU_CLICK,        1 },
            { DEVICE_CTRL_GRIP_CLICK,           1 },
            { DEVICE_CTRL_GRIP_VALUE,           3 },
            { DEVICE_CTRL_JOYSTICK_VALUE,       4 },  // Float2D
            { DEVICE_CTRL_JOYSTICK_CLICK,       1 },
            { DEVICE_CTRL_JOYSTICK_TOUCH,       1 },
            { DEVICE_CTRL_TRACKPAD_VALUE,       4 },
            { DEVICE_CTRL_TRACKPAD_CLICK,       1 },
            { DEVICE_CTRL_TRACKPAD_TOUCH,       1 },
            { DEVICE_CTRL_VOLUME_UP_CLICK,      1 },
            { DEVICE_CTRL_VOLUME_DOWN_CLICK,    1 },
            { DEVICE_CTRL_DPAD_UP_CLICK,        1 },
            { DEVICE_CTRL_DPAD_DOWN_CLICK,      1 },
            { DEVICE_CTRL_DPAD_LEFT_CLICK,      1 },
            { DEVICE_CTRL_DPAD_RIGHT_CLICK,     1 },
            { DEVICE_CTRL_X_CLICK,              1 },
            { DEVICE_CTRL_X_TOUCH,              1 },
            { DEVICE_CTRL_Y_CLICK,              1 },
            { DEVICE_CTRL_Y_TOUCH,              1 },
            { DEVICE_CTRL_A_CLICK,              1 },
            { DEVICE_CTRL_A_TOUCH,              1 },
            { DEVICE_CTRL_B_CLICK,              1 },
            { DEVICE_CTRL_B_TOUCH,              1 },
            { DEVICE_CTRL_HAPTIC,               5 },  // Float3D
            // Mouse
            { DEVICE_MOUSE_POS,                 4 },  // Float2D
            { DEVICE_MOUSE_L_CLICK,             1 },
            { DEVICE_MOUSE_R_CLICK,             1 },
            { DEVICE_MOUSE_M_CLICK,             1 },
            { DEVICE_MOUSE_M_TRACK,             2 },  // int64
            { DEVICE_MOUSE_X1_CLICK,            1 },
            { DEVICE_MOUSE_X2_CLICK,            1 },
            { DEVICE_MOUSE_H_TRACK,             2 },  // int64
            // Keyboard
            { DEVICE_KEYBOARD_KEYS,             2 },  // int64
            { DEVICE_KEYBOARD_CHARACTER,        2 },
            // Touchscreen
            { DEVICE_TOUCHSCREEN_TOUCH,         2 },  // interface (serialized)
            // Game controller
            { DEVICE_CTRL_TRIGGER_LEFT_VALUE,   3 },
            { DEVICE_CTRL_TRIGGER_RIGHT_VALUE,  3 },
            { DEVICE_CTRL_JOYSTICK_LEFT_VALUE,  4 },
            { DEVICE_CTRL_JOYSTICK_LEFT_CLICK,  1 },
            { DEVICE_CTRL_JOYSTICK_RIGHT_VALUE, 4 },
            { DEVICE_CTRL_JOYSTICK_RIGHT_CLICK, 1 },
            { DEVICE_CTRL_GRIP_LEFT_CLICK,      1 },
            { DEVICE_CTRL_GRIP_RIGHT_CLICK,     1 },
            { DEVICE_CTRL_HAPTIC_STATE,         4 },  // Float2D
        };

        for (const auto& entry : typeMap)
        {
            if (id == entry.name)
                return entry.type;
        }

        return 0; // empty/unknown
    }

    // -------------------------------------------------------------------------
    // Connection lifecycle
    // -------------------------------------------------------------------------
    void ControllerManager::OnConnectionEstablished()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (auto& controller : m_Controllers)
        {
            if (controller != nullptr)
                controller->OnConnectionEstablished();
        }
    }

    void ControllerManager::OnConnectionTerminated()
    {
        // The browser's clean disconnect is advisory. Revoke every lease here
        // as well so shutdown/replacement cannot leave a VM target pressed.
        m_gamepadLeases.ReleaseAll();
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (auto& controller : m_Controllers)
        {
            if (controller != nullptr)
                controller->OnConnectionTerminated();
        }
    }

    // -------------------------------------------------------------------------
    // Start / Stop — manage update thread
    // AMD's UpdateThread runs at 1ms interval, calling Update() on all
    // controllers for polling-based state (cursor position, cursor bitmap)
    // -------------------------------------------------------------------------
    void ControllerManager::Start()
    {
        OnConnectionEstablished();

        if (!m_bUpdateRunning.load())
        {
            m_bUpdateRunning.store(true);
            m_UpdateThread = std::thread(&ControllerManager::UpdateThreadFunc, this);
        }

        m_bStarted.store(true);
    }

    void ControllerManager::Stop()
    {
        OnConnectionTerminated();

        m_bUpdateRunning.store(false);
        if (m_UpdateThread.joinable())
            m_UpdateThread.join();

        m_bStarted.store(false);
    }

    // -------------------------------------------------------------------------
    // UpdateThreadFunc — 1ms polling loop
    // AMD: while (!StopRequested()) { Update(); amf_sleep(1); }
    // -------------------------------------------------------------------------
    void ControllerManager::UpdateThreadFunc()
    {
        while (m_bUpdateRunning.load())
        {
            // A suspended browser stops keepalives. Expiry performs the same
            // atomic neutralize-and-destroy operation as an explicit detach.
            m_gamepadLeases.ExpireInactive();
            nsdk::transport_common::ServerTransport::Ptr transport;
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                for (auto& controller : m_Controllers)
                {
                    if (controller != nullptr)
                        controller->Update();
                }
                transport = m_pServerTransport;
            }
            // Sent without any lock: a slow connection must not hold up input.
            for (uint8_t slot = 0; transport && slot < MAX_GAMEPAD_SLOTS; ++slot)
            {
                if (const auto message = m_gamepadLeases.NextRumble(slot))
                    transport->SendGamepadRumble(*message);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

} // namespace nsdk::ctls::svr
