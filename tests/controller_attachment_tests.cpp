#include "../sdk/controllers/server/ControllerAttachment.h"
#include "../sdk/controllers/server/NimbuzzDualSenseHid.h"
#include "../sdk/controllers/server/NimbuzzGenericHid.h"
#include "../sdk/controllers/server/NimbuzzNativeHid.h"
#include "../sdk/controllers/server/VirtualControllerTarget.h"

#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <variant>

using namespace nsdk::ctls;
using namespace nsdk::ctls::svr;

namespace
{
    struct FakeGamepadTarget final : IGamepadSlotTarget
    {
        explicit FakeGamepadTarget(uint8_t targetSlot)
            : slot(targetSlot)
        {
        }

        uint8_t GetGamepadSlot() const noexcept override { return slot; }

        bool AttachVirtualTarget(ControllerTargetProfile requested) override
        {
            ++attachCalls;
            if (!allowCreate || refusedProfile == requested)
                return false;
            profile = requested;
            return true;
        }

        ControllerTargetProfile GetAttachedTargetProfile() const noexcept override
        {
            return profile;
        }

        void NeutralizeAndDetachVirtualTarget() noexcept override
        {
            ++neutralizeCalls;
            state = {};
            profile = ControllerTargetProfile::NONE;
        }

        void DispatchGamepadInput(
            const char* eventID,
            const CtlEvent& event) override
        {
            ++dispatchCalls;
            if (std::strcmp(eventID, "/in/tr/l/val") == 0)
            {
                if (const auto* value = std::get_if<float>(&event.value))
                    state.leftTrigger = *value;
            }
            else if (std::strcmp(eventID, "/in/tr/r/val") == 0)
            {
                if (const auto* value = std::get_if<float>(&event.value))
                    state.rightTrigger = *value;
            }
            else if (std::strcmp(eventID, "/in/js/l/val") == 0)
            {
                if (const auto* value = std::get_if<Float2D>(&event.value))
                {
                    state.leftX = value->x;
                    state.leftY = value->y;
                }
            }
            else if (std::strcmp(eventID, "/in/js/r/val") == 0)
            {
                if (const auto* value = std::get_if<Float2D>(&event.value))
                {
                    state.rightX = value->x;
                    state.rightY = value->y;
                }
            }
            else if (std::strcmp(eventID, "/in/a/click") == 0)
            {
                if (const auto* value = std::get_if<bool>(&event.value))
                {
                    if (*value)
                        state.buttons |= 1u;
                    else
                        state.buttons &= ~1u;
                }
            }
        }

        void DispatchGamepadAnalog(const GamepadAnalogState& analog) override
        {
            ++dispatchCalls;
            state.leftX = analog.leftX;
            state.leftY = analog.leftY;
            state.rightX = analog.rightX;
            state.rightY = analog.rightY;
            state.leftTrigger = analog.leftTrigger;
            state.rightTrigger = analog.rightTrigger;
        }

        GamepadRumble GetRumble() const noexcept override { return rumble; }

        uint8_t slot;
        GamepadRumble rumble;
        bool allowCreate = true;
        ControllerTargetProfile refusedProfile = ControllerTargetProfile::NONE;
        int attachCalls = 0;
        int neutralizeCalls = 0;
        int dispatchCalls = 0;
        ControllerTargetProfile profile = ControllerTargetProfile::NONE;
        VirtualControllerState state;
    };

    bool Check(bool condition, const char* expression, int line)
    {
        if (!condition)
        {
            std::cerr << "CHECK failed at line " << line << ": " << expression << "\n";
            return false;
        }
        return true;
    }

#define CHECK(expression) \
    do { if (!Check((expression), #expression, __LINE__)) return false; } while (false)

    ControllerAttachmentRequest Request(
        ControllerSourceClass source,
        uint8_t slot = 0,
        uint32_t sequence = 1)
    {
        ControllerAttachmentRequest request;
        request.requestedSlot = slot;
        request.source = source;
        request.capabilities = CONTROLLER_CAP_STANDARD_GAMEPAD_V1;
        request.sequence = sequence;
        return request;
    }

    CtlEvent Trigger(float value)
    {
        CtlEvent event;
        event.value = value;
        return event;
    }

    CtlEvent Stick(float x, float y)
    {
        CtlEvent event;
        event.value = Float2D{x, y};
        return event;
    }

    CtlEvent Button(bool value)
    {
        CtlEvent event;
        event.value = value;
        return event;
    }

    bool TestWireSerializationAndParsing()
    {
        const ControllerAttachmentRequest request =
            Request(ControllerSourceClass::DUALSENSE, 3, 42);
        std::array<uint8_t, CONTROLLER_ATTACHMENT_REQUEST_WIRE_SIZE> wire{
            request.protocolVersion,
            request.requestedSlot,
            static_cast<uint8_t>(request.source),
            request.capabilitySchemaVersion,
            static_cast<uint8_t>(request.capabilities & 0xffu),
            static_cast<uint8_t>((request.capabilities >> 8u) & 0xffu),
            static_cast<uint8_t>((request.capabilities >> 16u) & 0xffu),
            static_cast<uint8_t>((request.capabilities >> 24u) & 0xffu),
            42, 0, 0, 0
        };
        ControllerAttachmentRequest parsed;
        CHECK(ParseControllerAttachmentRequestPayload(
            wire.data(), wire.size(), &parsed));
        CHECK(parsed.protocolVersion == CONTROLLER_ATTACHMENT_PROTOCOL_VERSION);
        CHECK(parsed.requestedSlot == 3);
        CHECK(parsed.source == ControllerSourceClass::DUALSENSE);
        CHECK(parsed.capabilities == CONTROLLER_CAP_STANDARD_GAMEPAD_V1);
        CHECK(parsed.sequence == 42);
        CHECK(!ParseControllerAttachmentRequestPayload(
            wire.data(), wire.size() - 1, &parsed));

        ControllerAttachmentResponse response;
        response.slot = 3;
        response.result = ControllerAttachmentResult::DS4_COMPATIBILITY;
        response.target = ControllerTargetProfile::DUALSHOCK4;
        response.generation = 9;
        response.sequence = 42;
        const auto responseWire =
            SerializeControllerAttachmentResponsePayload(response);
        CHECK(responseWire[0] == CONTROLLER_ATTACHMENT_PROTOCOL_VERSION);
        CHECK(responseWire[1] == 3);
        CHECK(responseWire[2] ==
              static_cast<uint8_t>(ControllerAttachmentResult::DS4_COMPATIBILITY));
        CHECK(responseWire[3] ==
              static_cast<uint8_t>(ControllerTargetProfile::DUALSHOCK4));
        CHECK(responseWire[4] == 9);
        CHECK(responseWire[8] == 42);
        return true;
    }

    bool TestTargetSelectionAndPolicy()
    {
        FakeGamepadTarget target(0);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&target);

        const auto ps4 = leases.Attach(100, Request(ControllerSourceClass::DUALSHOCK4));
        CHECK(ps4.result == ControllerAttachmentResult::ACCEPTED_DS4);
        CHECK(ps4.target == ControllerTargetProfile::DUALSHOCK4);
        CHECK(target.profile == ControllerTargetProfile::DUALSHOCK4);
        leases.ReleaseSession(100);

        const auto ps5 = leases.Attach(101, Request(ControllerSourceClass::DUALSENSE));
        CHECK(ps5.result == ControllerAttachmentResult::ACCEPTED_DUALSENSE);
        CHECK(ps5.target == ControllerTargetProfile::DUALSENSE);
        CHECK(target.profile == ControllerTargetProfile::DUALSENSE);
        leases.ReleaseSession(101);

        FakeGamepadTarget ds4Fallback(0);
        ds4Fallback.refusedProfile = ControllerTargetProfile::DUALSENSE;
        GamepadSlotLeaseManager fallbackLeases;
        fallbackLeases.RegisterTarget(&ds4Fallback);
        const auto ps5Fallback =
            fallbackLeases.Attach(101, Request(ControllerSourceClass::DUALSENSE));
        CHECK(ps5Fallback.result == ControllerAttachmentResult::DS4_COMPATIBILITY);
        CHECK(ps5Fallback.target == ControllerTargetProfile::DUALSHOCK4);
        CHECK(ds4Fallback.profile == ControllerTargetProfile::DUALSHOCK4);
        fallbackLeases.ReleaseSession(101);

        ControllerAttachmentPolicy noPs5Compatibility;
        noPs5Compatibility.allowDualSenseNative = false;
        noPs5Compatibility.allowDualSenseDs4Compatibility = false;
        leases.SetPolicy(noPs5Compatibility);
        const auto ps5CompatibilityRejected =
            leases.Attach(101, Request(ControllerSourceClass::DUALSENSE));
        CHECK(ps5CompatibilityRejected.result == ControllerAttachmentResult::REJECTED_POLICY);
        leases.SetPolicy(ControllerAttachmentPolicy{});

        const auto xbox = leases.Attach(102, Request(ControllerSourceClass::XBOX));
        CHECK(xbox.result == ControllerAttachmentResult::ACCEPTED_X360);
        CHECK(xbox.target == ControllerTargetProfile::XBOX360);
        leases.ReleaseSession(102);

        const auto genericRejected =
            leases.Attach(103, Request(ControllerSourceClass::GENERIC));
        CHECK(genericRejected.result == ControllerAttachmentResult::REJECTED_POLICY);

        auto incomplete = Request(ControllerSourceClass::XBOX);
        incomplete.capabilities = CONTROLLER_CAP_STANDARD_MAPPING;
        const auto incompleteRejected = leases.Attach(103, incomplete);
        CHECK(incompleteRejected.result ==
              ControllerAttachmentResult::REJECTED_CAPABILITIES);

        auto invalidSource = Request(ControllerSourceClass::XBOX);
        invalidSource.source = static_cast<ControllerSourceClass>(99);
        const auto invalidSourceRejected = leases.Attach(103, invalidSource);
        CHECK(invalidSourceRejected.result ==
              ControllerAttachmentResult::REJECTED_SOURCE);

        ControllerAttachmentPolicy genericPolicy;
        genericPolicy.genericPolicy = GenericGamepadPolicy::X360_COMPATIBILITY;
        leases.SetPolicy(genericPolicy);
        const auto genericMapped =
            leases.Attach(103, Request(ControllerSourceClass::GENERIC));
        CHECK(genericMapped.result ==
              ControllerAttachmentResult::GENERIC_X360_COMPATIBILITY);
        CHECK(genericMapped.target == ControllerTargetProfile::XBOX360);
        leases.ReleaseSession(103);

        ControllerAttachmentPolicy xboxOnly;
        xboxOnly.targetPolicy = GamepadTargetType::XBOX360;
        leases.SetPolicy(xboxOnly);
        const auto ps4Rejected =
            leases.Attach(104, Request(ControllerSourceClass::DUALSHOCK4));
        CHECK(ps4Rejected.result == ControllerAttachmentResult::REJECTED_POLICY);
        const auto ps5Rejected =
            leases.Attach(104, Request(ControllerSourceClass::DUALSENSE));
        CHECK(ps5Rejected.result == ControllerAttachmentResult::REJECTED_POLICY);
        return true;
    }

    bool TestPlayStationAsXbox()
    {
        FakeGamepadTarget target(0);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&target);
        ControllerAttachmentPolicy policy;
        policy.playStationAsXbox = true;

        for (const auto pinned : {GamepadTargetType::AUTO, GamepadTargetType::XBOX360})
        {
            policy.targetPolicy = pinned;
            leases.SetPolicy(policy);
            for (const auto source :
                 {ControllerSourceClass::DUALSHOCK4, ControllerSourceClass::DUALSENSE})
            {
                const auto response = leases.Attach(610, Request(source));
                CHECK(response.result == ControllerAttachmentResult::ACCEPTED_X360);
                CHECK(response.target == ControllerTargetProfile::XBOX360);
                CHECK(target.profile == ControllerTargetProfile::XBOX360);
                CHECK(!(response.capabilityLoss & CAPABILITY_LOSS_RUMBLE));
                leases.ReleaseSession(610);
            }
        }

        // An operator who pins a PlayStation target gets one.
        policy.targetPolicy = GamepadTargetType::DUALSHOCK4;
        leases.SetPolicy(policy);
        CHECK(leases.Attach(611, Request(ControllerSourceClass::DUALSENSE)).target ==
              ControllerTargetProfile::DUALSHOCK4);
        leases.ReleaseSession(611);
        policy.targetPolicy = GamepadTargetType::DUALSENSE;
        leases.SetPolicy(policy);
        CHECK(leases.Attach(612, Request(ControllerSourceClass::DUALSENSE)).target ==
              ControllerTargetProfile::DUALSENSE);
        leases.ReleaseSession(612);
        return true;
    }

    bool TestPlayStationOnlyAttachmentPolicy()
    {
        FakeGamepadTarget target(0);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&target);

        ControllerAttachmentPolicy playStationOnly;
        playStationOnly.targetPolicy = GamepadTargetType::DUALSHOCK4;
        playStationOnly.genericPolicy = GenericGamepadPolicy::REJECT;
        playStationOnly.legacyPolicy = LegacyGamepadPolicy::REJECT;
        playStationOnly.allowDualSenseDs4Compatibility = true;
        leases.SetPolicy(playStationOnly);

        const auto dualSense =
            leases.Attach(600, Request(ControllerSourceClass::DUALSENSE));
        CHECK(dualSense.result == ControllerAttachmentResult::DS4_COMPATIBILITY);
        CHECK(dualSense.target == ControllerTargetProfile::DUALSHOCK4);
        CHECK(target.profile == ControllerTargetProfile::DUALSHOCK4);
        leases.ReleaseSession(600);

        const auto dualShock4 =
            leases.Attach(601, Request(ControllerSourceClass::DUALSHOCK4));
        CHECK(dualShock4.result == ControllerAttachmentResult::ACCEPTED_DS4);
        CHECK(dualShock4.target == ControllerTargetProfile::DUALSHOCK4);
        leases.ReleaseSession(601);

        const auto xbox = leases.Attach(602, Request(ControllerSourceClass::XBOX));
        CHECK(xbox.result == ControllerAttachmentResult::REJECTED_POLICY);

        const auto generic = leases.Attach(603, Request(ControllerSourceClass::GENERIC));
        CHECK(generic.result == ControllerAttachmentResult::REJECTED_POLICY);

        auto legacy = Request(ControllerSourceClass::UNKNOWN);
        legacy.legacy = true;
        const auto legacyRejected = leases.Attach(604, legacy);
        CHECK(legacyRejected.result == ControllerAttachmentResult::REJECTED_POLICY);
        return true;
    }

    bool TestLeasesAreSessionScopedAndNeutralized()
    {
        FakeGamepadTarget slot0(0);
        FakeGamepadTarget slot1(1);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&slot0);
        leases.RegisterTarget(&slot1);

        const auto first = leases.Attach(200, Request(ControllerSourceClass::XBOX, 0, 10));
        CHECK(IsAcceptedControllerAttachmentResult(first.result));
        CHECK(leases.DispatchInput(
            200, 0, first.generation, 11, false, "/in/tr/l/val", Trigger(0.42f)));
        CHECK(leases.DispatchInput(
            200, 0, first.generation, 12, false, "/in/tr/r/val", Trigger(0.63f)));
        CHECK(leases.DispatchInput(
            200, 0, first.generation, 13, false, "/in/js/l/val", Stick(0.25f, -0.5f)));
        CHECK(leases.DispatchInput(
            200, 0, first.generation, 14, false, "/in/js/r/val", Stick(-0.25f, 0.5f)));
        CHECK(leases.DispatchInput(
            200, 0, first.generation, 15, false, "/in/a/click", Button(true)));
        CHECK(slot0.state.leftTrigger == 0.42f);
        CHECK(slot0.state.rightTrigger == 0.63f);
        CHECK(slot0.state.leftX == 0.25f);
        CHECK(slot0.state.leftY == -0.5f);
        CHECK(slot0.state.rightX == -0.25f);
        CHECK(slot0.state.rightY == 0.5f);
        CHECK(slot0.state.buttons == 1u);

        const auto conflict =
            leases.Attach(201, Request(ControllerSourceClass::XBOX, 0, 1));
        CHECK(conflict.result == ControllerAttachmentResult::REJECTED_SLOT_IN_USE);
        CHECK(slot0.state.leftTrigger == 0.42f);

        const auto liveRetarget =
            leases.Attach(200, Request(ControllerSourceClass::DUALSHOCK4, 0, 16));
        CHECK(liveRetarget.result ==
              ControllerAttachmentResult::REJECTED_REATTACH_REQUIRED);
        CHECK(slot0.profile == ControllerTargetProfile::XBOX360);

        const auto otherSlot =
            leases.Attach(201, Request(ControllerSourceClass::XBOX, 1, 1));
        CHECK(IsAcceptedControllerAttachmentResult(otherSlot.result));
        CHECK(slot1.profile == ControllerTargetProfile::XBOX360);

        CHECK(leases.Detach(200, 0, first.generation, 16, false));
        CHECK(slot0.profile == ControllerTargetProfile::NONE);
        CHECK(slot0.state.leftTrigger == 0.0f);
        CHECK(slot0.state.rightTrigger == 0.0f);
        CHECK(slot0.state.leftX == 0.0f);
        CHECK(slot0.state.leftY == 0.0f);
        CHECK(slot0.state.rightX == 0.0f);
        CHECK(slot0.state.rightY == 0.0f);
        CHECK(slot0.state.buttons == 0);
        CHECK(!leases.HasLease(200, 0, first.generation));
        CHECK(leases.HasLease(201, 1, otherSlot.generation));
        return true;
    }

    bool TestLegacyAndFailurePaths()
    {
        FakeGamepadTarget target(0);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&target);

        auto legacy = Request(ControllerSourceClass::UNKNOWN, 0, 0);
        legacy.legacy = true;
        const auto legacyResponse = leases.Attach(300, legacy);
        CHECK(legacyResponse.result ==
              ControllerAttachmentResult::LEGACY_X360_COMPATIBILITY);
        CHECK(leases.DispatchInput(
            300, 0, 0, 0, true, "/in/tr/r/val", Trigger(0.63f)));
        CHECK(target.state.rightTrigger == 0.63f);
        leases.ReleaseSession(300);
        CHECK(target.state.rightTrigger == 0.0f);

        auto legacyPs5 = Request(ControllerSourceClass::DUALSENSE, 0, 0);
        legacyPs5.legacy = true;
        const auto legacyPs5Response = leases.Attach(300, legacyPs5);
        CHECK(legacyPs5Response.result ==
              ControllerAttachmentResult::ACCEPTED_DUALSENSE);
        CHECK(legacyPs5Response.target == ControllerTargetProfile::DUALSENSE);
        leases.ReleaseSession(300);

        ControllerAttachmentPolicy xboxOnly;
        xboxOnly.targetPolicy = GamepadTargetType::XBOX360;
        leases.SetPolicy(xboxOnly);
        const auto legacyPs5Rejected = leases.Attach(300, legacyPs5);
        CHECK(legacyPs5Rejected.result == ControllerAttachmentResult::REJECTED_POLICY);

        ControllerAttachmentPolicy rejectLegacy;
        rejectLegacy.legacyPolicy = LegacyGamepadPolicy::REJECT;
        leases.SetPolicy(rejectLegacy);
        const auto rejectedLegacy = leases.Attach(300, legacy);
        CHECK(rejectedLegacy.result == ControllerAttachmentResult::REJECTED_POLICY);

        FakeGamepadTarget failing(1);
        failing.allowCreate = false;
        GamepadSlotLeaseManager failedLeases;
        failedLeases.RegisterTarget(&failing);
        const auto failed =
            failedLeases.Attach(301, Request(ControllerSourceClass::XBOX, 1));
        CHECK(failed.result ==
              ControllerAttachmentResult::REJECTED_PROVIDER_UNAVAILABLE);
        CHECK(failing.neutralizeCalls == 1);
        CHECK(failing.profile == ControllerTargetProfile::NONE);
        return true;
    }

    bool TestIdempotentAttachmentAndInputValidation()
    {
        FakeGamepadTarget target(0);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&target);

        const auto request = Request(ControllerSourceClass::XBOX, 0, 100);
        const auto attached = leases.Attach(500, request);
        CHECK(IsAcceptedControllerAttachmentResult(attached.result));
        const auto replayed = leases.Attach(500, request);
        CHECK(replayed.generation == attached.generation);
        CHECK(replayed.sequence == attached.sequence);
        CHECK(target.attachCalls == 1);

        const CtlEvent nonFinite =
            Trigger(std::numeric_limits<float>::quiet_NaN());
        CHECK(!leases.DispatchInput(
            500, 0, attached.generation, 101, false, "/in/tr/l/val", nonFinite));
        CtlEvent flagged = Trigger(0.4f);
        flagged.flags = 1;
        CHECK(!leases.DispatchInput(
            500, 0, attached.generation, 101, false, "/in/tr/l/val", flagged));
        CHECK(leases.DispatchInput(
            500, 0, attached.generation, 101, false, "/in/tr/l/val", Trigger(0.4f)));

        CHECK(!leases.DispatchInput(
            500, 0, attached.generation, 102, false, "/in/js/l/val", Stick(1.1f, 0.0f)));
        CHECK(leases.DispatchInput(
            500, 0, attached.generation, 102, false, "/in/js/l/val", Stick(0.1f, -0.2f)));
        CHECK(!leases.DispatchInput(
            500, 0, attached.generation, 103, false, "/in/not-a-gamepad-control", Button(true)));
        CHECK(leases.DispatchInput(
            500, 0, attached.generation, 103, false, "/in/a/click", Button(true)));
        // Full left from a native XInput client.
        CHECK(leases.DispatchInput(
            500, 0, attached.generation, 104, false, "/in/js/r/val",
            Stick(-32768 / 32767.0f, 0.0f)));
        CHECK(target.state.leftTrigger == 0.4f);
        CHECK(target.state.leftX == 0.1f);
        CHECK(target.state.leftY == -0.2f);
        CHECK(target.state.buttons == 1u);
        return true;
    }

    bool TestSequencingAndTimeout()
    {
        FakeGamepadTarget target(0);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&target);

        const auto attached =
            leases.Attach(400, Request(ControllerSourceClass::XBOX, 0, 20));
        CHECK(IsAcceptedControllerAttachmentResult(attached.result));
        CHECK(leases.DispatchInput(
            400, 0, attached.generation, 21, false, "/in/tr/l/val", Trigger(0.25f)));
        CHECK(!leases.DispatchInput(
            400, 0, attached.generation, 23, false, "/in/tr/l/val", Trigger(0.75f)));
        const auto keepalive =
            leases.KeepAlive(400, 0, attached.generation, 22);
        CHECK(keepalive.result == ControllerAttachmentResult::ACCEPTED_X360);
        const auto stale =
            leases.KeepAlive(400, 0, attached.generation, 22);
        CHECK(stale.result == ControllerAttachmentResult::REJECTED_STALE_SEQUENCE);

        leases.ExpireInactive(
            GamepadSlotLeaseManager::Clock::now() +
            GamepadSlotLeaseManager::LEASE_TIMEOUT);
        CHECK(target.profile == ControllerTargetProfile::NONE);
        CHECK(target.state.leftTrigger == 0.0f);
        return true;
    }

    bool TestAnalogStateNewestWins()
    {
        GamepadSlotLeaseManager manager;
        FakeGamepadTarget target(0);
        manager.RegisterTarget(&target);
        const auto first = manager.Attach(7, Request(ControllerSourceClass::DUALSENSE));
        CHECK(IsAcceptedControllerAttachmentResult(first.result));

        GamepadAnalogState state;
        state.leftX = 0.5f;
        state.rightTrigger = 1.0f;
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 5, state));
        CHECK(target.state.leftX == 0.5f && target.state.rightTrigger == 1.0f);

        // Late and repeated states are dropped, a gap is not an error.
        GamepadAnalogState late;
        late.leftX = -1.0f;
        CHECK(!manager.DispatchAnalog(7, 0, first.generation, 4, late));
        CHECK(!manager.DispatchAnalog(7, 0, first.generation, 5, late));
        CHECK(target.state.leftX == 0.5f);
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 900, late));
        CHECK(target.state.leftX == -1.0f);

        // Only a real movement out of the rest position shows a player.
        bool moved = true;
        GamepadAnalogState held = late;
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 901, held, &moved) && !moved);
        held.leftX = -0.99f; // flicker
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 902, held, &moved) && !moved);
        held.leftX = 0.05f; // let go
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 903, held, &moved) && !moved);
        held.leftX = -1.0f; // the same position again
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 904, held, &moved) && moved);
        held.leftTrigger = 0.3f;
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 905, held, &moved) && moved);
        CHECK(!manager.DispatchAnalog(7, 0, first.generation, 905, state, &moved) && !moved);

        // Buttons keep their own strict sequence next to it.
        CtlEvent click;
        click.value = true;
        CHECK(manager.DispatchInput(7, 0, first.generation, 2, false, "/in/a/click", click));
        CHECK(manager.DispatchInput(7, 0, first.generation, 3, false, "/in/tp/click", click));

        CHECK(!manager.DispatchAnalog(8, 0, first.generation, 1000, state));
        CHECK(!manager.DispatchAnalog(7, 1, first.generation, 1000, state));
        CHECK(!manager.DispatchAnalog(7, 0, first.generation + 1, 1000, state));
        CHECK(!manager.DispatchAnalog(0, 0, first.generation, 1000, state));

        // It counts as a sign of life, and a new lease starts from the beginning.
        const auto now = GamepadSlotLeaseManager::Clock::now();
        CHECK(manager.DispatchAnalog(7, 0, first.generation, 1000, state));
        manager.ExpireInactive(now + GamepadSlotLeaseManager::LEASE_TIMEOUT -
                               std::chrono::seconds(1));
        CHECK(manager.HasLease(7, 0, first.generation));
        manager.ReleaseSession(7);
        CHECK(!manager.DispatchAnalog(7, 0, first.generation, 1001, state));
        const auto second =
            manager.Attach(7, Request(ControllerSourceClass::DUALSENSE, 0, 20));
        CHECK(second.generation != first.generation);
        CHECK(!manager.DispatchAnalog(7, 0, first.generation, 1002, state));
        CHECK(manager.DispatchAnalog(7, 0, second.generation, 1, state));
        return true;
    }

    bool TestRumbleMessages()
    {
        using namespace std::chrono_literals;
        GamepadSlotLeaseManager manager;
        FakeGamepadTarget target(2);
        manager.RegisterTarget(&target);
        auto now = GamepadSlotLeaseManager::Clock::now();

        target.rumble = {200, 100};
        CHECK(!manager.NextRumble(2, now)); // nobody owns the pad
        target.rumble = {};
        const auto first =
            manager.Attach(7, Request(ControllerSourceClass::DUALSENSE, 2));
        CHECK(IsAcceptedControllerAttachmentResult(first.result));
        CHECK(!manager.NextRumble(2, now)); // still
        CHECK(!manager.NextRumble(MAX_GAMEPAD_SLOTS, now));

        // A change goes out at once and to the owner only.
        target.rumble = {200, 100};
        auto message = manager.NextRumble(2, now);
        CHECK(message && message->session == 7 && message->slot == 2);
        CHECK(message->generation == first.generation && message->sequence == 1);
        CHECK((message->rumble == GamepadRumble{200, 100}));
        CHECK(!manager.NextRumble(1, now));

        // Changes that follow faster are merged, the last one is not lost.
        target.rumble = {10, 0};
        CHECK(!manager.NextRumble(2, now + 3ms));
        target.rumble = {255, 0};
        CHECK(!manager.NextRumble(2, now + 7ms));
        message = manager.NextRumble(2, now + 8ms);
        CHECK(message && message->sequence == 2 && message->rumble.strong == 255);

        // While it runs it is repeated well within the browser's timeout.
        now += 8ms;
        CHECK(!manager.NextRumble(2, now + 99ms));
        for (uint32_t i = 1; i <= 100; ++i)
        {
            now += 100ms;
            message = manager.NextRumble(2, now);
            CHECK(message && message->sequence == 2 + i && message->rumble.strong == 255);
        }

        // A stop goes out at once and is repeated until the timeout covers it.
        target.rumble = {};
        now += 20ms;
        message = manager.NextRumble(2, now);
        CHECK(message && message->rumble == GamepadRumble{});
        int repeats = 0;
        for (auto later = 1ms; later < 5s; later += 1ms)
        {
            if (const auto again = manager.NextRumble(2, now + later))
            {
                ++repeats;
                CHECK(again->rumble == GamepadRumble{} && later < GAMEPAD_RUMBLE_TIMEOUT);
            }
        }
        CHECK(repeats == 4);

        // A new lease starts from the beginning, with the motors off.
        target.rumble = {1, 0};
        now += 6s;
        CHECK(manager.NextRumble(2, now).has_value());
        manager.ReleaseSession(7);
        CHECK(!manager.NextRumble(2, now + 1s));
        target.rumble = {};
        const auto second =
            manager.Attach(8, Request(ControllerSourceClass::DUALSENSE, 2, 5));
        CHECK(!manager.NextRumble(2, now + 2s));
        target.rumble = {0, 9};
        message = manager.NextRumble(2, now + 2s);
        CHECK(message && message->session == 8 && message->sequence == 1);
        CHECK(message->generation == second.generation && message->rumble.weak == 9);

        const auto wire = SerializeGamepadRumblePayload(
            {7, 3, 0x01020304u, 0x0A0B0C0Du, {200, 100}});
        const std::array<uint8_t, 11> expected{
            3, 4, 3, 2, 1, 0x0D, 0x0C, 0x0B, 0x0A, 200, 100};
        CHECK(wire == expected);

        // Old clients cannot do anything with it.
        ControllerAttachmentRequest legacy =
            Request(ControllerSourceClass::XBOX, 2, 0);
        legacy.legacy = true;
        manager.ReleaseAll();
        CHECK(IsAcceptedControllerAttachmentResult(manager.Attach(9, legacy).result));
        CHECK(!manager.NextRumble(2, now + 3s));

        CHECK(!(DescribeControllerCapabilityLoss(
                    ControllerSourceClass::DUALSENSE,
                    ControllerTargetProfile::DUALSHOCK4) & CAPABILITY_LOSS_RUMBLE));
        CHECK(DescribeControllerCapabilityLoss(
                  ControllerSourceClass::XBOX,
                  ControllerTargetProfile::GENERIC_HID) & CAPABILITY_LOSS_RUMBLE);
        return true;
    }

    bool TestKeepAliveRevokesDeadTarget()
    {
        FakeGamepadTarget target(0);
        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&target);

        const auto attached =
            leases.Attach(700, Request(ControllerSourceClass::XBOX, 0, 1));
        CHECK(IsAcceptedControllerAttachmentResult(attached.result));
        CHECK(IsAcceptedControllerAttachmentResult(
            leases.KeepAlive(700, 0, attached.generation, 2).result));

        // The provider lost its guest device without a detach.
        target.profile = ControllerTargetProfile::NONE;
        const auto dead = leases.KeepAlive(700, 0, attached.generation, 3);
        CHECK(dead.result == ControllerAttachmentResult::REJECTED_STALE_SEQUENCE);
        CHECK(dead.generation == 0);
        CHECK(target.neutralizeCalls == 1);
        CHECK(!leases.HasLease(700, 0, attached.generation));

        const auto again =
            leases.Attach(700, Request(ControllerSourceClass::XBOX, 0, 4));
        CHECK(again.result == ControllerAttachmentResult::ACCEPTED_X360);
        CHECK(again.generation != attached.generation);
        return true;
    }

    // Semantic bits carried by VirtualControllerState::buttons, mirroring
    // GamepadButton in GameControllerSvr.cpp, which is .cpp-local.
    enum : uint32_t
    {
        TEST_DPAD_UP    = 0x0001,
        TEST_DPAD_RIGHT = 0x0008,
        TEST_START      = 0x0010,
        TEST_GUIDE      = 0x0400,
        TEST_TOUCHPAD   = 0x0800,
        TEST_A          = 0x1000
    };

    int16_t ReadReportAxis(const NimbuzzGenericHidReport& report, size_t offset)
    {
        return static_cast<int16_t>(
            static_cast<uint16_t>(report[offset]) |
            static_cast<uint16_t>(static_cast<uint16_t>(report[offset + 1]) << 8u));
    }

    // The guest reads these bytes by offset, so a moved field corrupts axes
    // rather than failing a length check. The offsets and the vertical-axis
    // negation are pinned here as well as by NimbuzzGenericHid.h's asserts.
    bool TestGenericHidReportLayout()
    {
        VirtualControllerState state;
        state.leftX = 1.0f;
        state.leftY = 1.0f;      // +Y up in the SDK, so this must encode negative
        state.rightX = -1.0f;
        state.rightY = -1.0f;
        state.leftTrigger = 1.0f;
        state.rightTrigger = 0.0f;
        state.buttons = TEST_A | TEST_START | TEST_GUIDE | TEST_DPAD_UP | TEST_DPAD_RIGHT;

        const NimbuzzGenericHidReport report = EncodeNimbuzzGenericHidStateReport(
            state, NIMBUZZ_GENERIC_HID_CONTROL_REPORT_ID);
        CHECK(report.size() == NIMBUZZ_GENERIC_HID_REPORT_SIZE);
        CHECK(report[NIMBUZZ_HID_OFF_REPORT_ID] ==
              NIMBUZZ_GENERIC_HID_CONTROL_REPORT_ID);
        CHECK(report[NIMBUZZ_HID_OFF_BUTTONS] ==
              (NIMBUZZ_HID_BTN_SOUTH | NIMBUZZ_HID_BTN_MENU));
        CHECK(report[NIMBUZZ_HID_OFF_BUTTONS + 1] == (NIMBUZZ_HID_BTN_GUIDE >> 8u));
        CHECK(report[NIMBUZZ_HID_OFF_HAT] == NIMBUZZ_HID_HAT_NORTHEAST);
        CHECK(ReadReportAxis(report, NIMBUZZ_HID_OFF_LEFT_X) ==
              NIMBUZZ_GENERIC_HID_AXIS_MAX);
        CHECK(ReadReportAxis(report, NIMBUZZ_HID_OFF_LEFT_Y) ==
              -NIMBUZZ_GENERIC_HID_AXIS_MAX);
        CHECK(ReadReportAxis(report, NIMBUZZ_HID_OFF_RIGHT_X) ==
              -NIMBUZZ_GENERIC_HID_AXIS_MAX);
        CHECK(ReadReportAxis(report, NIMBUZZ_HID_OFF_RIGHT_Y) ==
              NIMBUZZ_GENERIC_HID_AXIS_MAX);
        CHECK(report[NIMBUZZ_HID_OFF_LEFT_TRIGGER] == NIMBUZZ_GENERIC_HID_TRIGGER_MAX);
        CHECK(report[NIMBUZZ_HID_OFF_RIGHT_TRIGGER] == 0);
        CHECK(report[NIMBUZZ_HID_OFF_RESERVED] == 0);
        CHECK(report[NIMBUZZ_HID_OFF_RESERVED + 1] == 0);

        const NimbuzzGenericHidReport neutral = EncodeNimbuzzGenericHidStateReport(
            VirtualControllerState{}, NIMBUZZ_GENERIC_HID_INPUT_REPORT_ID);
        CHECK(neutral[NIMBUZZ_HID_OFF_REPORT_ID] == NIMBUZZ_GENERIC_HID_INPUT_REPORT_ID);
        CHECK(neutral[NIMBUZZ_HID_OFF_HAT] == NIMBUZZ_HID_HAT_NULL);
        for (size_t offset = NIMBUZZ_HID_OFF_BUTTONS;
             offset < NIMBUZZ_GENERIC_HID_REPORT_SIZE;
             ++offset)
        {
            // A centered stick must be exactly zero, not a rounded midpoint.
            if (offset != NIMBUZZ_HID_OFF_HAT)
                CHECK(neutral[offset] == 0);
        }
        return true;
    }

    bool TestDualSenseUsbReportLayout()
    {
        VirtualControllerState state;
        state.leftX = 1.0f;
        state.leftY = 1.0f;
        state.rightX = -1.0f;
        state.rightY = -1.0f;
        state.leftTrigger = 1.0f;
        state.rightTrigger = 0.0f;
        state.buttons = TEST_A | TEST_START | TEST_GUIDE | TEST_DPAD_UP | TEST_DPAD_RIGHT;

        const NimbuzzDualSenseHidReport report = EncodeNimbuzzDualSenseUsbInputReport(
            state, NIMBUZZ_DUALSENSE_INPUT_REPORT_ID, 7);
        CHECK(report.size() == NIMBUZZ_DUALSENSE_REPORT_SIZE);
        CHECK(report[DS5_OFF_REPORT_ID] == NIMBUZZ_DUALSENSE_INPUT_REPORT_ID);
        CHECK(report[DS5_OFF_LEFT_X] == 255);
        CHECK(report[DS5_OFF_LEFT_Y] == 0);
        CHECK(report[DS5_OFF_RIGHT_X] == 0);
        CHECK(report[DS5_OFF_RIGHT_Y] == 255);
        CHECK(report[DS5_OFF_L2] == 255);
        CHECK(report[DS5_OFF_R2] == 0);
        CHECK(report[DS5_OFF_SEQUENCE] == 7);
        CHECK((report[DS5_OFF_BUTTONS0] & DS5_BTN0_HAT_MASK) == DS5_HAT_NORTHEAST);
        CHECK((report[DS5_OFF_BUTTONS0] & DS5_BTN0_CROSS) != 0);
        CHECK((report[DS5_OFF_BUTTONS1] & DS5_BTN1_OPTIONS) != 0);
        CHECK((report[DS5_OFF_BUTTONS1] & DS5_BTN1_L2) != 0);
        CHECK((report[DS5_OFF_BUTTONS2] & DS5_BTN2_PS) != 0);
        CHECK(report[DS5_OFF_TOUCH0] == DS5_TOUCH_INACTIVE);
        CHECK(report[DS5_OFF_TOUCH1] == DS5_TOUCH_INACTIVE);
        CHECK(report[DS5_OFF_STATUS0] == DS5_STATUS_WIRED_FULL);

        CHECK((report[DS5_OFF_BUTTONS2] & DS5_BTN2_TOUCH) == 0);
        state.buttons = TEST_TOUCHPAD;
        CHECK((EncodeNimbuzzDualSenseUsbInputReport(
                   state, NIMBUZZ_DUALSENSE_INPUT_REPORT_ID, 8)[DS5_OFF_BUTTONS2] &
               DS5_BTN2_TOUCH) != 0);

        const NimbuzzDualSenseHidReport neutral = EncodeNimbuzzDualSenseUsbInputReport(
            VirtualControllerState{}, NIMBUZZ_DUALSENSE_INPUT_REPORT_ID, 0);
        CHECK(neutral[DS5_OFF_LEFT_X] == DS5_STICK_CENTER);
        CHECK(neutral[DS5_OFF_LEFT_Y] == DS5_STICK_CENTER);
        CHECK(neutral[DS5_OFF_RIGHT_X] == DS5_STICK_CENTER);
        CHECK(neutral[DS5_OFF_RIGHT_Y] == DS5_STICK_CENTER);
        CHECK((neutral[DS5_OFF_BUTTONS0] & DS5_BTN0_HAT_MASK) == DS5_HAT_NULL);
        return true;
    }

    bool TestDualShock4UsbReportLayout()
    {
        VirtualControllerState state;
        state.leftX = 1.0f;
        state.leftY = 1.0f;
        state.rightX = -1.0f;
        state.rightY = -1.0f;
        state.leftTrigger = 1.0f;
        state.rightTrigger = 0.0f;
        state.buttons = TEST_A | TEST_START | TEST_GUIDE | TEST_DPAD_UP | TEST_DPAD_RIGHT;

        const NimbuzzDualShock4HidReport report = EncodeNimbuzzDualShock4UsbInputReport(
            state, NIMBUZZ_DS4_INPUT_REPORT_ID, 7);
        CHECK(report.size() == NIMBUZZ_DS4_REPORT_SIZE);
        CHECK(report[DS4_OFF_REPORT_ID] == NIMBUZZ_DS4_INPUT_REPORT_ID);
        CHECK(report[DS4_OFF_LEFT_X] == 255);
        CHECK(report[DS4_OFF_LEFT_Y] == 0);
        CHECK(report[DS4_OFF_RIGHT_X] == 0);
        CHECK(report[DS4_OFF_RIGHT_Y] == 255);
        CHECK(report[DS4_OFF_L2] == 255);
        CHECK(report[DS4_OFF_R2] == 0);
        CHECK((report[DS4_OFF_BUTTONS0] & DS4_BTN0_HAT_MASK) == DS4_HAT_NORTHEAST);
        CHECK((report[DS4_OFF_BUTTONS0] & DS4_BTN0_CROSS) != 0);
        CHECK((report[DS4_OFF_BUTTONS1] & DS4_BTN1_OPTIONS) != 0);
        CHECK((report[DS4_OFF_BUTTONS1] & DS4_BTN1_L2) != 0);
        CHECK((report[DS4_OFF_BUTTONS2] & DS4_BTN2_PS) != 0);
        CHECK(((report[DS4_OFF_BUTTONS2] >> 2) & 0x3F) == 7);

        CHECK((report[DS4_OFF_BUTTONS2] & DS4_BTN2_TOUCH) == 0);
        state.buttons = TEST_TOUCHPAD;
        CHECK((EncodeNimbuzzDualShock4UsbInputReport(
                   state, NIMBUZZ_DS4_INPUT_REPORT_ID, 8)[DS4_OFF_BUTTONS2] &
               DS4_BTN2_TOUCH) != 0);

        const NimbuzzDualShock4HidReport neutral = EncodeNimbuzzDualShock4UsbInputReport(
            VirtualControllerState{}, NIMBUZZ_DS4_INPUT_REPORT_ID, 0);
        CHECK(neutral[DS4_OFF_LEFT_X] == DS4_STICK_CENTER);
        CHECK(neutral[DS4_OFF_LEFT_Y] == DS4_STICK_CENTER);
        CHECK((neutral[DS4_OFF_BUTTONS0] & DS4_BTN0_HAT_MASK) == DS4_HAT_NULL);
        return true;
    }

    bool TestXboxHidReportLayout()
    {
        VirtualControllerState state;
        state.leftX = 1.0f;
        state.buttons = TEST_A;
        const NimbuzzXboxHidReport xbox = EncodeNimbuzzXboxHidStateReport(
            state, NIMBUZZ_GENERIC_HID_INPUT_REPORT_ID);
        const NimbuzzGenericHidReport generic = EncodeNimbuzzGenericHidStateReport(
            state, NIMBUZZ_GENERIC_HID_INPUT_REPORT_ID);
        CHECK(xbox == generic);
        CHECK((xbox[NIMBUZZ_HID_OFF_BUTTONS] & NIMBUZZ_HID_BTN_SOUTH) != 0);
        return true;
    }

    bool TestNativeHidProviderFallback()
    {
        struct DummyTarget final : IVirtualControllerTarget
        {
            ControllerTargetProfile GetProfile() const noexcept override
            {
                return ControllerTargetProfile::XBOX360;
            }
            bool IsReady() const noexcept override { return true; }
            void ApplyState(const VirtualControllerState&) noexcept override {}
            void Neutralize() noexcept override {}
        };
        struct FailingFactory final : IVirtualControllerTargetFactory
        {
            bool SupportsProfile(ControllerTargetProfile profile) const noexcept override
            {
                return profile == ControllerTargetProfile::XBOX360;
            }
            std::unique_ptr<IVirtualControllerTarget> Create(
                ControllerTargetProfile, int8_t) override
            {
                return nullptr;
            }
        };
        struct SucceedingFactory final : IVirtualControllerTargetFactory
        {
            bool SupportsProfile(ControllerTargetProfile profile) const noexcept override
            {
                return profile == ControllerTargetProfile::XBOX360;
            }
            std::unique_ptr<IVirtualControllerTarget> Create(
                ControllerTargetProfile, int8_t) override
            {
                return std::make_unique<DummyTarget>();
            }
        };

        VirtualControllerTargetRegistry registry;
        registry.RegisterProvider(std::make_unique<FailingFactory>());
        registry.RegisterProvider(std::make_unique<SucceedingFactory>());
        auto target = registry.Create(ControllerTargetProfile::XBOX360, 0);
        CHECK(target != nullptr);
        CHECK(target->GetProfile() == ControllerTargetProfile::XBOX360);
        CHECK(registry.SupportsProfile(ControllerTargetProfile::DUALSENSE) == false);
        return true;
    }

    // The Windows provider order on a guest with ViGEmBus but no UMDF device
    // nodes: the native provider claims both PlayStation profiles, fails to
    // open a slot, and ViGEm has to supply the DualShock 4.
    bool TestPlayStationFallsBackToVigemWithoutDeviceNodes()
    {
        struct NoDeviceNodesSink final : INimbuzzNativeHidReportSink
        {
            int openCalls = 0;
            bool OpenGamepadSlot(ControllerTargetProfile, uint8_t) noexcept override
            {
                ++openCalls;
                return false;
            }
            void CloseGamepadSlot(ControllerTargetProfile, uint8_t) noexcept override {}
            bool SubmitStateReport(
                ControllerTargetProfile, uint8_t, const uint8_t*, size_t) noexcept override
            {
                return false;
            }
        };
        struct VigemLikeTarget final : IVirtualControllerTarget
        {
            explicit VigemLikeTarget(ControllerTargetProfile p) : profile(p) {}
            ControllerTargetProfile GetProfile() const noexcept override { return profile; }
            bool IsReady() const noexcept override { return true; }
            void ApplyState(const VirtualControllerState&) noexcept override {}
            void Neutralize() noexcept override {}
            ControllerTargetProfile profile;
        };
        struct VigemLikeFactory final : IVirtualControllerTargetFactory
        {
            bool SupportsProfile(ControllerTargetProfile profile) const noexcept override
            {
                return profile == ControllerTargetProfile::XBOX360 ||
                       profile == ControllerTargetProfile::DUALSHOCK4;
            }
            std::unique_ptr<IVirtualControllerTarget> Create(
                ControllerTargetProfile profile, int8_t) override
            {
                return std::make_unique<VigemLikeTarget>(profile);
            }
        };
        struct RegistrySlotTarget final : IGamepadSlotTarget
        {
            uint8_t GetGamepadSlot() const noexcept override { return 0; }
            bool AttachVirtualTarget(ControllerTargetProfile profile) override
            {
                target = registry.Create(profile, 0);
                return target != nullptr;
            }
            ControllerTargetProfile GetAttachedTargetProfile() const noexcept override
            {
                return target ? target->GetProfile() : ControllerTargetProfile::NONE;
            }
            void NeutralizeAndDetachVirtualTarget() noexcept override { target.reset(); }
            void DispatchGamepadInput(const char*, const CtlEvent&) override {}
            void DispatchGamepadAnalog(const GamepadAnalogState&) override {}
            VirtualControllerTargetRegistry registry;
            std::unique_ptr<IVirtualControllerTarget> target;
        };

        struct SinkRegistration
        {
            explicit SinkRegistration(INimbuzzNativeHidReportSink* sink)
            {
                NimbuzzNativeHidTargetFactory::SetReportSink(sink);
            }
            ~SinkRegistration() { NimbuzzNativeHidTargetFactory::SetReportSink(nullptr); }
        };

        NoDeviceNodesSink sink;
        const SinkRegistration registration(&sink);
        using Scope = NimbuzzNativeHidTargetFactory::Scope;
        RegistrySlotTarget slot;
        slot.registry.RegisterProvider(
            std::make_unique<NimbuzzNativeHidTargetFactory>(Scope::PlayStation));
        slot.registry.RegisterProvider(std::make_unique<VigemLikeFactory>());
        slot.registry.RegisterProvider(
            std::make_unique<NimbuzzNativeHidTargetFactory>(Scope::Xbox));

        GamepadSlotLeaseManager leases;
        leases.RegisterTarget(&slot);
        // The policy the Windows service passes.
        ControllerAttachmentPolicy service;
        service.genericPolicy = GenericGamepadPolicy::X360_COMPATIBILITY;
        service.legacyPolicy = LegacyGamepadPolicy::REJECT;
        leases.SetPolicy(service);

        const auto ps5 = leases.Attach(800, Request(ControllerSourceClass::DUALSENSE));
        CHECK(ps5.result == ControllerAttachmentResult::DS4_COMPATIBILITY);
        CHECK(ps5.target == ControllerTargetProfile::DUALSHOCK4);
        CHECK(sink.openCalls == 2); // DualSense, then native DualShock 4
        leases.ReleaseSession(800);

        const auto ps4 = leases.Attach(801, Request(ControllerSourceClass::DUALSHOCK4));
        CHECK(ps4.result == ControllerAttachmentResult::ACCEPTED_DS4);
        CHECK(sink.openCalls == 3);
        leases.ReleaseSession(801);

        const auto xbox = leases.Attach(802, Request(ControllerSourceClass::XBOX));
        CHECK(xbox.result == ControllerAttachmentResult::ACCEPTED_X360);
        leases.ReleaseSession(802);

        const auto generic = leases.Attach(803, Request(ControllerSourceClass::GENERIC));
        CHECK(generic.result == ControllerAttachmentResult::GENERIC_X360_COMPATIBILITY);
        CHECK(generic.target == ControllerTargetProfile::XBOX360);
        CHECK(sink.openCalls == 3); // ViGEm is tried before native Xbox HID
        leases.ReleaseSession(803);
        return true;
    }
}

int main()
{
    const bool passed =
        TestWireSerializationAndParsing() &&
        TestTargetSelectionAndPolicy() &&
        TestPlayStationAsXbox() &&
        TestPlayStationOnlyAttachmentPolicy() &&
        TestLeasesAreSessionScopedAndNeutralized() &&
        TestLegacyAndFailurePaths() &&
        TestIdempotentAttachmentAndInputValidation() &&
        TestSequencingAndTimeout() &&
        TestAnalogStateNewestWins() &&
        TestRumbleMessages() &&
        TestKeepAliveRevokesDeadTarget() &&
        TestGenericHidReportLayout() &&
        TestDualSenseUsbReportLayout() &&
        TestDualShock4UsbReportLayout() &&
        TestXboxHidReportLayout() &&
        TestNativeHidProviderFallback() &&
        TestPlayStationFallsBackToVigemWithoutDeviceNodes();
    if (passed)
        std::cout << "controller attachment tests passed\n";
    return passed ? 0 : 1;
}
