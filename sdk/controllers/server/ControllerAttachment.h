#pragma once

#include "../ControllerTypes.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>

namespace nsdk::ctls::svr
{
    // Versioned, privacy-minimised browser-to-server attachment contract.
    // Wire payloads contain only these values; Gamepad.id, VID/PID, serials,
    // HID paths, and raw reports are intentionally absent.
    constexpr uint8_t CONTROLLER_ATTACHMENT_PROTOCOL_VERSION = 1;
    constexpr uint8_t CONTROLLER_CAPABILITY_SCHEMA_VERSION = 1;
    constexpr uint8_t MAX_GAMEPAD_SLOTS = 4;

    enum ControllerCapability : uint32_t
    {
        CONTROLLER_CAP_STANDARD_MAPPING = 1u << 0,
        CONTROLLER_CAP_FOUR_AXES        = 1u << 1,
        CONTROLLER_CAP_SEVENTEEN_BUTTONS = 1u << 2,
        CONTROLLER_CAP_ANALOG_TRIGGERS  = 1u << 3,
        CONTROLLER_CAP_GUIDE_BUTTON     = 1u << 4
    };

    constexpr uint32_t CONTROLLER_CAP_KNOWN_MASK =
        CONTROLLER_CAP_STANDARD_MAPPING |
        CONTROLLER_CAP_FOUR_AXES |
        CONTROLLER_CAP_SEVENTEEN_BUTTONS |
        CONTROLLER_CAP_ANALOG_TRIGGERS |
        CONTROLLER_CAP_GUIDE_BUTTON;
    constexpr uint32_t CONTROLLER_CAP_STANDARD_GAMEPAD_V1 =
        CONTROLLER_CAP_STANDARD_MAPPING |
        CONTROLLER_CAP_FOUR_AXES |
        CONTROLLER_CAP_SEVENTEEN_BUTTONS |
        CONTROLLER_CAP_ANALOG_TRIGGERS |
        CONTROLLER_CAP_GUIDE_BUTTON;

    struct ControllerAttachmentRequest
    {
        uint8_t protocolVersion = CONTROLLER_ATTACHMENT_PROTOCOL_VERSION;
        uint8_t requestedSlot = 0;
        ControllerSourceClass source = ControllerSourceClass::UNKNOWN;
        uint8_t capabilitySchemaVersion = CONTROLLER_CAPABILITY_SCHEMA_VERSION;
        uint32_t capabilities = 0;
        uint32_t sequence = 0;

        // Compatibility-only input synthesized from GAMEPAD_CONNECT. Legacy
        // requests have no acknowledgement, capability schema, generation, or
        // input sequence, so their behavior is deliberately policy-gated.
        bool legacy = false;
    };

    struct ControllerAttachmentResponse
    {
        uint8_t protocolVersion = CONTROLLER_ATTACHMENT_PROTOCOL_VERSION;
        uint8_t slot = 0;
        ControllerAttachmentResult result =
            ControllerAttachmentResult::REJECTED_PROTOCOL;
        ControllerTargetProfile target = ControllerTargetProfile::NONE;
        uint32_t generation = 0;
        uint32_t sequence = 0;

        // Server-side only. The v1 acknowledgement is a frozen 12-byte payload
        // with no room for it, so it is never serialized; it exists so the host
        // records what a mapping gave up rather than discarding it.
        ControllerCapabilityLoss capabilityLoss = CAPABILITY_LOSS_NONE;
    };

    constexpr bool IsAcceptedControllerAttachmentResult(
        ControllerAttachmentResult result) noexcept
    {
        return result == ControllerAttachmentResult::ACCEPTED_X360 ||
               result == ControllerAttachmentResult::ACCEPTED_DS4 ||
               result == ControllerAttachmentResult::DS4_COMPATIBILITY ||
               result == ControllerAttachmentResult::GENERIC_X360_COMPATIBILITY ||
               result == ControllerAttachmentResult::LEGACY_X360_COMPATIBILITY ||
               result == ControllerAttachmentResult::ACCEPTED_GENERIC_HID ||
               result == ControllerAttachmentResult::XBOX_GENERIC_HID_COMPATIBILITY ||
               result == ControllerAttachmentResult::DS4_GENERIC_HID_COMPATIBILITY ||
               result == ControllerAttachmentResult::DUALSENSE_GENERIC_HID_COMPATIBILITY ||
               result == ControllerAttachmentResult::ACCEPTED_DUALSENSE;
    }

    // Declares what a physical source class loses on a virtual target. Only the
    // ViGEm targets return rumble, and no target transports finger positions,
    // motion, or lighting.
    ControllerCapabilityLoss DescribeControllerCapabilityLoss(
        ControllerSourceClass source,
        ControllerTargetProfile target) noexcept;

    struct ControllerAttachmentPolicy
    {
        // "auto", "xbox", and "ds4" CLI policy is resolved into this value.
        // FORCE_X360 rejects known PlayStation source classes unless
        // playStationAsXbox is set.
        GamepadTargetType targetPolicy = GamepadTargetType::AUTO;
        // Give PlayStation controllers an Xbox 360 target, because many PC games
        // only know XInput. A policy pinned to DS4 or DualSense wins.
        bool playStationAsXbox = false;
        GenericGamepadPolicy genericPolicy = GenericGamepadPolicy::REJECT;
        LegacyGamepadPolicy legacyPolicy = LegacyGamepadPolicy::X360_COMPATIBILITY;
        bool allowDualSenseNative = true;
        bool allowDualSenseDs4Compatibility = true;

        // Off by default: the Nimbuzz UMDF driver is not signed or installed,
        // so no session may be given that target implicitly. Enabling it also
        // requires a build with the provider compiled in; otherwise attachment
        // fails with REJECTED_PROVIDER_UNAVAILABLE instead of falling back.
        GenericHidTargetPolicy genericHidPolicy = GenericHidTargetPolicy::DISABLED;
    };

    // The exact body length after the input message type byte.
    constexpr size_t CONTROLLER_ATTACHMENT_REQUEST_WIRE_SIZE = 12;
    constexpr size_t CONTROLLER_ATTACHMENT_RESPONSE_WIRE_SIZE = 12;

    // Request body:
    // [protocol:u8][slot:u8][source:u8][capability-schema:u8]
    // [capabilities:u32 LE][sequence:u32 LE]
    //
    // Response body:
    // [protocol:u8][slot:u8][result:u8][target:u8]
    // [generation:u32 LE][request-or-keepalive-sequence:u32 LE]
    bool ParseControllerAttachmentRequestPayload(
        const uint8_t* data,
        size_t size,
        ControllerAttachmentRequest* out) noexcept;
    std::array<uint8_t, CONTROLLER_ATTACHMENT_RESPONSE_WIRE_SIZE>
    SerializeControllerAttachmentResponsePayload(
        const ControllerAttachmentResponse& response) noexcept;

    // Sticks and triggers of one pad. Every message carries all of them, so the
    // newest one replaces whatever came before it and none has to be waited for.
    struct GamepadAnalogState
    {
        float leftX = 0.0f; // -1..1, right and up are positive
        float leftY = 0.0f;
        float rightX = 0.0f;
        float rightY = 0.0f;
        float leftTrigger = 0.0f; // 0..1
        float rightTrigger = 0.0f;
    };

    // For the idle timer only: a stick or trigger shows that a player is there
    // when it moves this much and is out of its rest position. A held, drifting
    // or flickering one does not. The game always gets the exact values.
    constexpr float GAMEPAD_STICK_REST = 0.08f;
    constexpr float GAMEPAD_STICK_MOVE = 0.02f;

    // Speed of the motors as the game set it, 0 is off. strong is the large one.
    struct GamepadRumble
    {
        uint8_t strong = 0;
        uint8_t weak = 0;
        bool operator==(const GamepadRumble&) const = default;
    };

    struct GamepadRumbleMessage
    {
        uint64_t session = 0;
        uint8_t slot = 0;
        uint32_t generation = 0;
        uint32_t sequence = 0; // the browser drops a message older than its last one
        GamepadRumble rumble;
    };

    // The body after the message type byte:
    // [slot:u8][generation:u32 LE][sequence:u32 LE][strong:u8][weak:u8]
    constexpr size_t GAMEPAD_RUMBLE_WIRE_SIZE = 11;
    std::array<uint8_t, GAMEPAD_RUMBLE_WIRE_SIZE> SerializeGamepadRumblePayload(
        const GamepadRumbleMessage& message) noexcept;

    // The browser stops the motors when it hears nothing for the timeout, so a
    // dead connection cannot leave a controller vibrating. That is why a running
    // vibration is repeated. A stop is repeated until the timeout covers it.
    constexpr std::chrono::milliseconds GAMEPAD_RUMBLE_TIMEOUT{500};
    constexpr std::chrono::milliseconds GAMEPAD_RUMBLE_REPEAT{100};
    constexpr std::chrono::milliseconds GAMEPAD_RUMBLE_MIN_INTERVAL{8};

    // A gamepad injector exposes only the semantic slot lifecycle to the
    // lease manager. Individual Windows/Linux providers sit behind this
    // boundary and never receive browser device identity.
    class IGamepadSlotTarget
    {
    public:
        virtual ~IGamepadSlotTarget() = default;

        virtual uint8_t GetGamepadSlot() const noexcept = 0;
        virtual bool AttachVirtualTarget(ControllerTargetProfile profile) = 0;
        virtual ControllerTargetProfile GetAttachedTargetProfile() const noexcept = 0;
        virtual void NeutralizeAndDetachVirtualTarget() noexcept = 0;
        virtual void DispatchGamepadInput(
            const char* eventID,
            const nsdk::ctls::CtlEvent& event) = 0;
        virtual void DispatchGamepadAnalog(const GamepadAnalogState& state) = 0;
        // Called for every slot each millisecond, so it must not wait.
        virtual GamepadRumble GetRumble() const noexcept { return {}; }
    };

    // Owns session-scoped slot leases. Its mutex covers validation, target
    // creation/destruction, neutralisation, and input dispatch, so an old
    // session cannot race a replacement over global /ctrlGame0.
    class GamepadSlotLeaseManager
    {
    public:
        using Clock = std::chrono::steady_clock;
        static constexpr std::chrono::seconds LEASE_TIMEOUT{8};

        void SetPolicy(const ControllerAttachmentPolicy& policy);
        void RegisterTarget(IGamepadSlotTarget* target);
        void UnregisterTarget(IGamepadSlotTarget* target);

        ControllerAttachmentResponse Attach(
            uint64_t session,
            const ControllerAttachmentRequest& request);
        bool Detach(
            uint64_t session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            bool legacy);
        ControllerAttachmentResponse KeepAlive(
            uint64_t session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence);
        bool DispatchInput(
            uint64_t session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            bool legacy,
            const char* eventID,
            const nsdk::ctls::CtlEvent& event);
        // Has its own sequence, because it travels on an unordered channel: a
        // state older than the last one applied is dropped, gaps are normal.
        bool DispatchAnalog(
            uint64_t session,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            const GamepadAnalogState& state,
            bool* playerMoved = nullptr);
        // The vibration message that is due for this slot, if any. The caller
        // sends it, because a slow connection must not hold the lease lock.
        std::optional<GamepadRumbleMessage> NextRumble(
            uint8_t slot,
            Clock::time_point now = Clock::now());
        void ReleaseSession(uint64_t session);
        void ReleaseAll();
        void ExpireInactive(Clock::time_point now = Clock::now());

        // Kept public for deterministic unit tests and diagnostic assertions.
        bool HasLease(uint64_t session, uint8_t slot, uint32_t generation) const;

    private:
        struct SlotLease
        {
            IGamepadSlotTarget* target = nullptr;
            uint64_t ownerSession = 0;
            uint32_t generation = 0;
            uint32_t attachSequence = 0;
            uint32_t lastSequence = 0;
            uint32_t lastAnalogSequence = 0;
            GamepadAnalogState restedAnalog; // from here the next move is measured
            GamepadRumble sentRumble;
            uint32_t rumbleSequence = 0;
            Clock::time_point rumbleSentAt{};
            Clock::time_point rumbleChangedAt{};
            ControllerSourceClass source = ControllerSourceClass::UNKNOWN;
            uint32_t capabilities = 0;
            ControllerAttachmentResponse response;
            Clock::time_point lastActivity{};
            bool active = false;
            bool legacy = false;
        };

        static bool IsValidSource(ControllerSourceClass source) noexcept;
        static ControllerAttachmentResponse Reject(
            uint8_t slot,
            uint32_t sequence,
            ControllerAttachmentResult result) noexcept;
        static ControllerAttachmentResponse Select(
            const ControllerAttachmentRequest& request,
            const ControllerAttachmentPolicy& policy) noexcept;
        static bool IsValidInput(
            const char* eventID,
            const nsdk::ctls::CtlEvent& event) noexcept;
        static bool IsNextSequence(uint32_t previous, uint32_t next) noexcept;
        static void Revoke(SlotLease& lease) noexcept;

        mutable std::mutex m_mutex;
        std::array<SlotLease, MAX_GAMEPAD_SLOTS> m_slots{};
        ControllerAttachmentPolicy m_policy;
    };
} // namespace nsdk::ctls::svr
