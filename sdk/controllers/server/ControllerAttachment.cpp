#include "ControllerAttachment.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>

namespace
{
    uint32_t ReadU32LE(const uint8_t* data) noexcept
    {
        return static_cast<uint32_t>(data[0]) |
               (static_cast<uint32_t>(data[1]) << 8u) |
               (static_cast<uint32_t>(data[2]) << 16u) |
               (static_cast<uint32_t>(data[3]) << 24u);
    }

    void WriteU32LE(uint8_t* data, uint32_t value) noexcept
    {
        data[0] = static_cast<uint8_t>(value & 0xffu);
        data[1] = static_cast<uint8_t>((value >> 8u) & 0xffu);
        data[2] = static_cast<uint8_t>((value >> 16u) & 0xffu);
        data[3] = static_cast<uint8_t>((value >> 24u) & 0xffu);
    }

    bool PlayerMoved(
        nsdk::ctls::svr::GamepadAnalogState& from,
        const nsdk::ctls::svr::GamepadAnalogState& to) noexcept
    {
        using namespace nsdk::ctls::svr;
        const auto moved = [&](float GamepadAnalogState::*control) {
            return std::abs(to.*control - from.*control) > GAMEPAD_STICK_MOVE;
        };
        bool any = false;
        bool outOfRest = false;
        for (float GamepadAnalogState::*control :
             {&GamepadAnalogState::leftX, &GamepadAnalogState::leftY,
              &GamepadAnalogState::rightX, &GamepadAnalogState::rightY,
              &GamepadAnalogState::leftTrigger, &GamepadAnalogState::rightTrigger})
        {
            if (!moved(control))
                continue;
            any = true;
            outOfRest |= std::abs(to.*control) >= GAMEPAD_STICK_REST;
        }
        if (any)
            from = to;
        return outOfRest;
    }
}

namespace nsdk::ctls::svr
{
    bool ParseControllerAttachmentRequestPayload(
        const uint8_t* data,
        size_t size,
        ControllerAttachmentRequest* out) noexcept
    {
        if (!data || !out || size != CONTROLLER_ATTACHMENT_REQUEST_WIRE_SIZE)
            return false;

        out->protocolVersion = data[0];
        out->requestedSlot = data[1];
        out->source = static_cast<ControllerSourceClass>(data[2]);
        out->capabilitySchemaVersion = data[3];
        out->capabilities = ReadU32LE(data + 4);
        out->sequence = ReadU32LE(data + 8);
        out->legacy = false;
        return true;
    }

    std::array<uint8_t, CONTROLLER_ATTACHMENT_RESPONSE_WIRE_SIZE>
    SerializeControllerAttachmentResponsePayload(
        const ControllerAttachmentResponse& response) noexcept
    {
        std::array<uint8_t, CONTROLLER_ATTACHMENT_RESPONSE_WIRE_SIZE> data{};
        data[0] = response.protocolVersion;
        data[1] = response.slot;
        data[2] = static_cast<uint8_t>(response.result);
        data[3] = static_cast<uint8_t>(response.target);
        WriteU32LE(data.data() + 4, response.generation);
        WriteU32LE(data.data() + 8, response.sequence);
        return data;
    }

    std::array<uint8_t, GAMEPAD_RUMBLE_WIRE_SIZE> SerializeGamepadRumblePayload(
        const GamepadRumbleMessage& message) noexcept
    {
        std::array<uint8_t, GAMEPAD_RUMBLE_WIRE_SIZE> data{};
        data[0] = message.slot;
        WriteU32LE(data.data() + 1, message.generation);
        WriteU32LE(data.data() + 5, message.sequence);
        data[9] = message.rumble.strong;
        data[10] = message.rumble.weak;
        return data;
    }

    ControllerCapabilityLoss DescribeControllerCapabilityLoss(
        ControllerSourceClass source,
        ControllerTargetProfile target) noexcept
    {
        ControllerCapabilityLoss loss = CAPABILITY_LOSS_NONE;
        if (target != ControllerTargetProfile::XBOX360 &&
            target != ControllerTargetProfile::DUALSHOCK4)
            loss |= CAPABILITY_LOSS_RUMBLE;

        switch (source)
        {
        case ControllerSourceClass::DUALSHOCK4:
            loss |= CAPABILITY_LOSS_TOUCHPAD |
                    CAPABILITY_LOSS_MOTION |
                    CAPABILITY_LOSS_PLAYER_LIGHTS;
            break;

        case ControllerSourceClass::DUALSENSE:
            loss |= CAPABILITY_LOSS_ADVANCED_HAPTICS |
                    CAPABILITY_LOSS_ADAPTIVE_TRIGGERS |
                    CAPABILITY_LOSS_TOUCHPAD |
                    CAPABILITY_LOSS_MOTION |
                    CAPABILITY_LOSS_PLAYER_LIGHTS;
            break;

        default:
            break;
        }
        return loss;
    }

    void GamepadSlotLeaseManager::SetPolicy(const ControllerAttachmentPolicy& policy)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_policy = policy;
    }

    void GamepadSlotLeaseManager::RegisterTarget(IGamepadSlotTarget* target)
    {
        if (!target || target->GetGamepadSlot() >= MAX_GAMEPAD_SLOTS)
            return;

        std::lock_guard<std::mutex> lock(m_mutex);
        SlotLease& lease = m_slots[target->GetGamepadSlot()];
        if (lease.active && lease.target != target)
            Revoke(lease);
        lease.target = target;
    }

    void GamepadSlotLeaseManager::UnregisterTarget(IGamepadSlotTarget* target)
    {
        if (!target || target->GetGamepadSlot() >= MAX_GAMEPAD_SLOTS)
            return;

        std::lock_guard<std::mutex> lock(m_mutex);
        SlotLease& lease = m_slots[target->GetGamepadSlot()];
        if (lease.target != target)
            return;
        Revoke(lease);
        lease.target = nullptr;
    }

    ControllerAttachmentResponse GamepadSlotLeaseManager::Attach(
        uint64_t session,
        const ControllerAttachmentRequest& request)
    {
        if (session == 0)
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_SESSION);
        if (request.requestedSlot >= MAX_GAMEPAD_SLOTS)
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_PROTOCOL);

        std::lock_guard<std::mutex> lock(m_mutex);
        ControllerAttachmentResponse response = Select(request, m_policy);
        if (!IsAcceptedControllerAttachmentResult(response.result))
            return response;

        SlotLease& lease = m_slots[request.requestedSlot];
        if (!lease.target)
        {
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_PROVIDER_UNAVAILABLE);
        }

        if (lease.active)
        {
            if (lease.ownerSession != session)
            {
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_SLOT_IN_USE);
            }

            // A retransmitted attach is idempotent only when it describes the
            // exact existing lease. Any profile/source change must first cross a
            // detach boundary; it never destroys/recreates the live target.
            if (lease.attachSequence == request.sequence &&
                lease.source == request.source &&
                lease.capabilities == request.capabilities &&
                lease.legacy == request.legacy &&
                lease.response.target == response.target)
            {
                return lease.response;
            }
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_REATTACH_REQUIRED);
        }

        bool targetAttached = false;
        try
        {
            targetAttached = lease.target->AttachVirtualTarget(response.target);
        }
        catch (...)
        {
            targetAttached = false;
        }
        if ((!targetAttached ||
             lease.target->GetAttachedTargetProfile() != response.target) &&
            response.target == ControllerTargetProfile::DUALSENSE &&
            m_policy.allowDualSenseDs4Compatibility &&
            m_policy.targetPolicy != GamepadTargetType::DUALSENSE)
        {
            // DualSense HID is preferred. If that provider is missing (unsigned
            // driver, no UHID), fall back to the labelled DS4 compatibility
            // target rather than leaving the pad dead. This is the same
            // Sunshine/ViGEm fallback, not a silent Xbox remap.
            lease.target->NeutralizeAndDetachVirtualTarget();
            response.result = ControllerAttachmentResult::DS4_COMPATIBILITY;
            response.target = ControllerTargetProfile::DUALSHOCK4;
            response.capabilityLoss =
                DescribeControllerCapabilityLoss(request.source, response.target);
            try
            {
                targetAttached = lease.target->AttachVirtualTarget(response.target);
            }
            catch (...)
            {
                targetAttached = false;
            }
        }
        if (!targetAttached ||
            lease.target->GetAttachedTargetProfile() != response.target)
        {
            // A provider may have allocated partially before reporting failure.
            // It must be neutralized/destroyed before the slot becomes available.
            lease.target->NeutralizeAndDetachVirtualTarget();
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_PROVIDER_UNAVAILABLE);
        }

        uint32_t nextGeneration = lease.generation + 1u;
        if (nextGeneration == 0)
            nextGeneration = 1;

        response.generation = nextGeneration;
        lease.ownerSession = session;
        lease.generation = nextGeneration;
        lease.attachSequence = request.sequence;
        lease.lastSequence = request.sequence;
        lease.source = request.source;
        lease.capabilities = request.capabilities;
        lease.response = response;
        lease.lastActivity = Clock::now();
        lease.active = true;
        lease.legacy = request.legacy;

        if (response.target == ControllerTargetProfile::DUALSENSE)
        {
            std::cerr << "[ControllerAttachment] DualSense HID gamepad lease"
                      << " slot=" << static_cast<int>(request.requestedSlot)
                      << " generation=" << response.generation
                      << " capability-loss=0x" << std::hex
                      << response.capabilityLoss << std::dec << "\n";
        }
        else if (response.target == ControllerTargetProfile::DUALSHOCK4)
        {
            std::cerr << "[ControllerAttachment] DualShock 4 HID gamepad lease"
                      << " slot=" << static_cast<int>(request.requestedSlot)
                      << " generation=" << response.generation
                      << " result=" << static_cast<int>(response.result)
                      << "\n";
        }
        else if (response.target == ControllerTargetProfile::XBOX360)
        {
            std::cerr << "[ControllerAttachment] Xbox HID gamepad lease"
                      << " slot=" << static_cast<int>(request.requestedSlot)
                      << " generation=" << response.generation
                      << "\n";
        }
        else if (response.target == ControllerTargetProfile::GENERIC_HID)
        {
            std::cerr << "[ControllerAttachment] generic HID gamepad lease"
                      << " slot=" << static_cast<int>(request.requestedSlot)
                      << " generation=" << response.generation
                      << " capability-loss=0x" << std::hex
                      << response.capabilityLoss << std::dec << "\n";
        }
        return response;
    }

    bool GamepadSlotLeaseManager::Detach(
        uint64_t session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        bool legacy)
    {
        if (session == 0 || slot >= MAX_GAMEPAD_SLOTS)
            return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        SlotLease& lease = m_slots[slot];
        if (!lease.active || lease.ownerSession != session)
            return false;

        if (legacy)
        {
            if (!lease.legacy)
                return false;
        }
        else if (generation == 0)
        {
            // A browser can disconnect before its attach acknowledgement arrives.
            // It sends generation 0 + the attach sequence to cancel only that
            // pending modern lease, never a later replacement lease.
            if (lease.legacy || lease.attachSequence != sequence)
                return false;
        }
        else
        {
            if (lease.legacy || lease.generation != generation ||
                !IsNextSequence(lease.lastSequence, sequence))
                return false;
        }

        Revoke(lease);
        return true;
    }

    ControllerAttachmentResponse GamepadSlotLeaseManager::KeepAlive(
        uint64_t session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence)
    {
        if (session == 0 || slot >= MAX_GAMEPAD_SLOTS)
            return Reject(slot, sequence, ControllerAttachmentResult::REJECTED_SESSION);

        std::lock_guard<std::mutex> lock(m_mutex);
        SlotLease& lease = m_slots[slot];
        if (!lease.active || lease.ownerSession != session)
            return Reject(slot, sequence, ControllerAttachmentResult::REJECTED_SESSION);
        if (lease.legacy || lease.generation != generation ||
            !IsNextSequence(lease.lastSequence, sequence))
        {
            return Reject(slot, sequence, ControllerAttachmentResult::REJECTED_STALE_SEQUENCE);
        }

        // A provider can lose its guest device after attachment. Renewing the
        // lease would report a dead pad as healthy, so revoke it instead; the
        // browser answers this rejection with a fresh attachment.
        if (!lease.target ||
            lease.target->GetAttachedTargetProfile() != lease.response.target)
        {
            Revoke(lease);
            return Reject(slot, sequence, ControllerAttachmentResult::REJECTED_STALE_SEQUENCE);
        }

        lease.lastSequence = sequence;
        lease.lastActivity = Clock::now();
        ControllerAttachmentResponse response = lease.response;
        response.sequence = sequence;
        return response;
    }

    bool GamepadSlotLeaseManager::DispatchInput(
        uint64_t session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        bool legacy,
        const char* eventID,
        const nsdk::ctls::CtlEvent& event)
    {
        if (session == 0 || slot >= MAX_GAMEPAD_SLOTS ||
            !IsValidInput(eventID, event))
            return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        SlotLease& lease = m_slots[slot];
        if (!lease.active || !lease.target || lease.ownerSession != session)
            return false;

        if (legacy)
        {
            if (!lease.legacy)
                return false;
        }
        else
        {
            if (lease.legacy || lease.generation != generation ||
                !IsNextSequence(lease.lastSequence, sequence))
                return false;
            lease.lastSequence = sequence;
        }

        lease.lastActivity = Clock::now();
        // The lease mutex remains held through dispatch. A concurrent detach,
        // timeout, or replacement cannot neutralize then receive stale input.
        try
        {
            lease.target->DispatchGamepadInput(eventID, event);
        }
        catch (...)
        {
            // Treat a provider-side dispatch fault like a failed target: reset
            // all state and make the slot available rather than leaving it held.
            Revoke(lease);
            return false;
        }
        return true;
    }

    bool GamepadSlotLeaseManager::DispatchAnalog(
        uint64_t session,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        const GamepadAnalogState& state,
        bool* playerMoved)
    {
        if (playerMoved)
            *playerMoved = false;
        if (session == 0 || slot >= MAX_GAMEPAD_SLOTS)
            return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        SlotLease& lease = m_slots[slot];
        if (!lease.active || !lease.target || lease.legacy ||
            lease.ownerSession != session || lease.generation != generation ||
            sequence <= lease.lastAnalogSequence)
            return false;

        lease.lastAnalogSequence = sequence;
        lease.lastActivity = Clock::now();
        const bool moved = PlayerMoved(lease.restedAnalog, state);
        if (playerMoved)
            *playerMoved = moved;
        try
        {
            lease.target->DispatchGamepadAnalog(state);
        }
        catch (...)
        {
            Revoke(lease); // Same rule as DispatchInput.
            return false;
        }
        return true;
    }

    std::optional<GamepadRumbleMessage> GamepadSlotLeaseManager::NextRumble(
        uint8_t slot,
        Clock::time_point now)
    {
        if (slot >= MAX_GAMEPAD_SLOTS)
            return std::nullopt;

        std::lock_guard<std::mutex> lock(m_mutex);
        SlotLease& lease = m_slots[slot];
        if (!lease.active || !lease.target || lease.legacy)
            return std::nullopt;

        const GamepadRumble rumble = lease.target->GetRumble();
        const auto sinceSent = now - lease.rumbleSentAt;
        if (rumble != lease.sentRumble)
        {
            if (sinceSent < GAMEPAD_RUMBLE_MIN_INTERVAL)
                return std::nullopt;
            lease.sentRumble = rumble;
            lease.rumbleChangedAt = now;
        }
        else if (sinceSent < GAMEPAD_RUMBLE_REPEAT ||
                 (rumble == GamepadRumble{} &&
                  now - lease.rumbleChangedAt >= GAMEPAD_RUMBLE_TIMEOUT))
        {
            return std::nullopt;
        }

        lease.rumbleSentAt = now;
        return GamepadRumbleMessage{
            lease.ownerSession, slot, lease.generation, ++lease.rumbleSequence, rumble};
    }

    void GamepadSlotLeaseManager::ReleaseSession(uint64_t session)
    {
        if (session == 0)
            return;

        std::lock_guard<std::mutex> lock(m_mutex);
        for (SlotLease& lease : m_slots)
        {
            if (lease.active && lease.ownerSession == session)
                Revoke(lease);
        }
    }

    void GamepadSlotLeaseManager::ReleaseAll()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (SlotLease& lease : m_slots)
            Revoke(lease);
    }

    void GamepadSlotLeaseManager::ExpireInactive(Clock::time_point now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t slot = 0; slot < m_slots.size(); ++slot)
        {
            SlotLease& lease = m_slots[slot];
            if (lease.active && now - lease.lastActivity >= LEASE_TIMEOUT)
            {
                std::cerr << "[ControllerAttachment] expiring gamepad lease"
                          << " session=" << lease.ownerSession
                          << " slot=" << slot
                          << " generation=" << lease.generation << "\n";
                Revoke(lease);
            }
        }
    }

    bool GamepadSlotLeaseManager::HasLease(
        uint64_t session,
        uint8_t slot,
        uint32_t generation) const
    {
        if (session == 0 || slot >= MAX_GAMEPAD_SLOTS)
            return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        const SlotLease& lease = m_slots[slot];
        return lease.active && lease.ownerSession == session &&
               lease.generation == generation;
    }

    bool GamepadSlotLeaseManager::IsValidSource(
        ControllerSourceClass source) noexcept
    {
        switch (source)
        {
        case ControllerSourceClass::UNKNOWN:
        case ControllerSourceClass::XBOX:
        case ControllerSourceClass::DUALSHOCK4:
        case ControllerSourceClass::DUALSENSE:
        case ControllerSourceClass::GENERIC:
            return true;
        default:
            return false;
        }
    }

    ControllerAttachmentResponse GamepadSlotLeaseManager::Reject(
        uint8_t slot,
        uint32_t sequence,
        ControllerAttachmentResult result) noexcept
    {
        ControllerAttachmentResponse response;
        response.slot = slot;
        response.result = result;
        response.target = ControllerTargetProfile::NONE;
        response.generation = 0;
        response.sequence = sequence;
        return response;
    }

    namespace
    {
        // Names the source family that reached the generic HID game pad. The
        // pad is one device for every source; only the acknowledgement records
        // which physical family was mapped onto it.
        ControllerAttachmentResult GenericHidResultForSource(
            ControllerSourceClass source) noexcept
        {
            switch (source)
            {
            case ControllerSourceClass::XBOX:
                return ControllerAttachmentResult::XBOX_GENERIC_HID_COMPATIBILITY;
            case ControllerSourceClass::DUALSHOCK4:
                return ControllerAttachmentResult::DS4_GENERIC_HID_COMPATIBILITY;
            case ControllerSourceClass::DUALSENSE:
                return ControllerAttachmentResult::DUALSENSE_GENERIC_HID_COMPATIBILITY;
            default:
                return ControllerAttachmentResult::ACCEPTED_GENERIC_HID;
            }
        }

        bool IsKnownControllerFamily(ControllerSourceClass source) noexcept
        {
            return source == ControllerSourceClass::XBOX ||
                   source == ControllerSourceClass::DUALSHOCK4 ||
                   source == ControllerSourceClass::DUALSENSE;
        }
    }

    ControllerAttachmentResponse GamepadSlotLeaseManager::Select(
        const ControllerAttachmentRequest& request,
        const ControllerAttachmentPolicy& policy) noexcept
    {
        if (!IsValidSource(request.source))
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_SOURCE);

        if (!request.legacy)
        {
            if (request.protocolVersion != CONTROLLER_ATTACHMENT_PROTOCOL_VERSION ||
                request.capabilitySchemaVersion != CONTROLLER_CAPABILITY_SCHEMA_VERSION ||
                request.sequence == 0 ||
                request.sequence == std::numeric_limits<uint32_t>::max())
            {
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_PROTOCOL);
            }
            if ((request.capabilities & ~CONTROLLER_CAP_KNOWN_MASK) != 0 ||
                (request.capabilities & CONTROLLER_CAP_STANDARD_GAMEPAD_V1) !=
                    CONTROLLER_CAP_STANDARD_GAMEPAD_V1)
            {
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_CAPABILITIES);
            }
        }
        else if (policy.legacyPolicy != LegacyGamepadPolicy::X360_COMPATIBILITY)
        {
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_POLICY);
        }

        auto accepted = [&request](
            ControllerAttachmentResult result,
            ControllerTargetProfile target) noexcept
        {
            ControllerAttachmentResponse response;
            response.slot = request.requestedSlot;
            response.result = result;
            response.target = target;
            response.sequence = request.sequence;
            response.capabilityLoss =
                DescribeControllerCapabilityLoss(request.source, target);
            return response;
        };

        // The generic HID game pad is reachable only through this operator
        // gate. A legacy request has no acknowledgement to learn a new target
        // from, and a pinned ViGEm target policy is an explicit instruction, so
        // neither is ever promoted onto the new device.
        if (!request.legacy &&
            policy.genericHidPolicy != GenericHidTargetPolicy::DISABLED &&
            policy.targetPolicy == GamepadTargetType::AUTO)
        {
            // An unrecognised pad reaches the generic target in both modes: a
            // device with no trusted family match has no business being given
            // an Xbox or PlayStation shaped device.
            if (policy.genericHidPolicy == GenericHidTargetPolicy::ALL_SOURCES ||
                !IsKnownControllerFamily(request.source))
            {
                return accepted(GenericHidResultForSource(request.source),
                                ControllerTargetProfile::GENERIC_HID);
            }
        }

        if (policy.playStationAsXbox &&
            (request.source == ControllerSourceClass::DUALSHOCK4 ||
             request.source == ControllerSourceClass::DUALSENSE) &&
            policy.targetPolicy != GamepadTargetType::DUALSHOCK4 &&
            policy.targetPolicy != GamepadTargetType::DUALSENSE)
        {
            return accepted(ControllerAttachmentResult::ACCEPTED_X360,
                            ControllerTargetProfile::XBOX360);
        }

        switch (request.source)
        {
        case ControllerSourceClass::XBOX:
            if (policy.targetPolicy == GamepadTargetType::DUALSHOCK4 ||
                policy.targetPolicy == GamepadTargetType::DUALSENSE)
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_POLICY);
            return accepted(ControllerAttachmentResult::ACCEPTED_X360,
                            ControllerTargetProfile::XBOX360);

        case ControllerSourceClass::DUALSHOCK4:
            if (policy.targetPolicy == GamepadTargetType::XBOX360)
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_POLICY);
            return accepted(ControllerAttachmentResult::ACCEPTED_DS4,
                            ControllerTargetProfile::DUALSHOCK4);

        case ControllerSourceClass::DUALSENSE:
            if (policy.targetPolicy == GamepadTargetType::XBOX360)
            {
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_POLICY);
            }
            if (policy.targetPolicy != GamepadTargetType::DUALSHOCK4 &&
                policy.allowDualSenseNative)
            {
                return accepted(ControllerAttachmentResult::ACCEPTED_DUALSENSE,
                                ControllerTargetProfile::DUALSENSE);
            }
            if (policy.targetPolicy == GamepadTargetType::XBOX360 ||
                !policy.allowDualSenseDs4Compatibility)
            {
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_POLICY);
            }
            return accepted(ControllerAttachmentResult::DS4_COMPATIBILITY,
                            ControllerTargetProfile::DUALSHOCK4);

        case ControllerSourceClass::UNKNOWN:
            if (request.legacy)
            {
                if (policy.targetPolicy == GamepadTargetType::DUALSHOCK4)
                {
                    return Reject(request.requestedSlot, request.sequence,
                                  ControllerAttachmentResult::REJECTED_POLICY);
                }
                return accepted(ControllerAttachmentResult::LEGACY_X360_COMPATIBILITY,
                                ControllerTargetProfile::XBOX360);
            }
            [[fallthrough]];

        case ControllerSourceClass::GENERIC:
            if (policy.targetPolicy == GamepadTargetType::DUALSHOCK4 ||
                policy.genericPolicy != GenericGamepadPolicy::X360_COMPATIBILITY)
            {
                return Reject(request.requestedSlot, request.sequence,
                              ControllerAttachmentResult::REJECTED_POLICY);
            }
            return accepted(ControllerAttachmentResult::GENERIC_X360_COMPATIBILITY,
                            ControllerTargetProfile::XBOX360);

        default:
            return Reject(request.requestedSlot, request.sequence,
                          ControllerAttachmentResult::REJECTED_SOURCE);
        }
    }

    bool GamepadSlotLeaseManager::IsValidInput(
        const char* eventID,
        const nsdk::ctls::CtlEvent& event) noexcept
    {
        // This is the final admission boundary for both modern binary input
        // and the legacy callback path. Keep the accepted semantic surface
        // small so neither malformed legacy input nor an accidental new caller
        // can advance a lease sequence or reach a provider.
        if (!eventID || event.flags != 0)
            return false;

        static constexpr const char* BUTTON_EVENTS[] = {
            "/in/a/click",
            "/in/b/click",
            "/in/x/click",
            "/in/y/click",
            "/in/grip/l/click",
            "/in/grip/r/click",
            "/in/menu/click",
            "/in/sys/click",
            "/in/js/l/click",
            "/in/js/r/click",
            "/in/dpad/up/click",
            "/in/dpad/dn/click",
            "/in/dpad/left/click",
            "/in/dpad/right/click",
            "/in/mode/click",
            "/in/tp/click",
        };
        for (const char* buttonEvent : BUTTON_EVENTS)
        {
            if (std::strcmp(eventID, buttonEvent) == 0)
                return std::get_if<bool>(&event.value) != nullptr;
        }

        if (std::strcmp(eventID, "/in/tr/l/val") == 0 ||
            std::strcmp(eventID, "/in/tr/r/val") == 0)
        {
            const auto* value = std::get_if<float>(&event.value);
            return value && std::isfinite(*value) &&
                   *value >= 0.0f && *value <= 1.0f;
        }

        if (std::strcmp(eventID, "/in/js/l/val") == 0 ||
            std::strcmp(eventID, "/in/js/r/val") == 0)
        {
            // Native clients send XInput's -32768 divided by 32767, as the AMD
            // reference does. Admit that; the controller clamps it to -1.
            constexpr float limit = 32768.0f / 32767.0f;
            const auto* value = std::get_if<nsdk::ctls::Float2D>(&event.value);
            return value && std::isfinite(value->x) && std::isfinite(value->y) &&
                   value->x >= -limit && value->x <= limit &&
                   value->y >= -limit && value->y <= limit;
        }

        return false;
    }

    bool GamepadSlotLeaseManager::IsNextSequence(
        uint32_t previous,
        uint32_t next) noexcept
    {
        // This reliable, ordered control stream uses strict successors. The
        // browser starts a new lease before uint32 wrap, so accepting wraparound
        // would only reopen a replay window.
        return previous != std::numeric_limits<uint32_t>::max() &&
               next == previous + 1u;
    }

    void GamepadSlotLeaseManager::Revoke(SlotLease& lease) noexcept
    {
        IGamepadSlotTarget* target = lease.target;
        if (lease.active && target)
            target->NeutralizeAndDetachVirtualTarget();

        const uint32_t generation = lease.generation;
        lease = SlotLease{};
        lease.target = target;
        lease.generation = generation;
    }
} // namespace nsdk::ctls::svr
