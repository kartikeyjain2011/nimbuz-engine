/*
 * NimbusStream SDK — Controller Types & Enums
 * AMD ref: sdk/controllers/ControllerTypes.h (ssdk::ctls)
 * Namespace: nsdk::ctls
 *
 * Core types shared across all controller subsystems:
 *   - CtlEvent: input event with variant value + flags
 *   - CTRL_DEVICE_TYPE: device classification enum
 *   - CTRL_DEVICE_STATE: connected/disconnected
 *   - POSE_VALIDITY_FLAGS: VR pose validity bitmask
 *   - CtlPose: 6DoF pose (position + orientation + velocity + acceleration)
 *
 * AMD uses amf::AMFVariantStruct for event values and AMFFloatPoint3D/4D
 * for pose data. We use our own lightweight equivalents.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <string>
#include <variant>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Lightweight variant for input event values
    // AMD uses amf::AMFVariantStruct (COM-style variant).
    // We use std::variant for type safety.
    // -------------------------------------------------------------------------
    struct Float2D { float x = 0.0f; float y = 0.0f; };
    struct Float3D { float x = 0.0f; float y = 0.0f; float z = 0.0f; };
    struct Float4D { float x = 0.0f; float y = 0.0f; float z = 0.0f; float w = 0.0f; };

    using EventValue = std::variant<
        std::monostate,     // empty/unknown
        bool,               // button press/release
        int64_t,            // integer value (scancode, wheel delta)
        float,              // analog value (trigger, battery)
        Float2D,            // 2D position (mouse, joystick, touchpad)
        Float3D,            // 3D value (haptic: amplitude, frequency, duration)
        Float4D             // quaternion (orientation)
    >;

    // -------------------------------------------------------------------------
    // CtlEvent — input event with value + flags
    // AMD: ssdk::ctls::CtlEvent { AMFVariantStruct value; uint64_t flags; }
    // -------------------------------------------------------------------------
    struct CtlEvent
    {
        EventValue  value;
        uint64_t    flags = 0;
    };

    // -------------------------------------------------------------------------
    // Device type classification
    // AMD: ssdk::ctls::CTRL_DEVICE_TYPE
    // -------------------------------------------------------------------------
    enum class CTRL_DEVICE_TYPE : int32_t
    {
        UNKNOWN         = 0,
        DISPLAY         = 1,
        VR_CONTROLLER   = 2,
        MOUSE           = 3,
        KEYBOARD        = 4,
        GAME_CONTROLLER = 5,
        TOUCHSCREEN     = 6,
        PEN             = 7,        // NimbusStream addition: pen/stylus
        SENSOR          = 8         // NimbusStream addition: motion sensors
    };

    // -------------------------------------------------------------------------
    // Device connection state
    // AMD: ssdk::ctls::CTRL_DEVICE_STATE
    // -------------------------------------------------------------------------
    enum class CTRL_DEVICE_STATE : int32_t
    {
        CONNECTED       = 0,
        DISCONNECTED    = 1
    };

    // -------------------------------------------------------------------------
    // Pose validity flags (VR tracking)
    // AMD: ssdk::ctls::POSE_VALIDITY_FLAG_BITS
    // -------------------------------------------------------------------------
    enum POSE_VALIDITY_FLAG_BITS : uint32_t
    {
        POSE_VALIDITY_NONE                      = 0x0000,
        POSE_VALIDITY_ORIENTATION               = 0x0001,
        POSE_VALIDITY_POSITION                  = 0x0002,
        POSE_VALIDITY_ORIENTATION_VELOCITY      = 0x0004,
        POSE_VALIDITY_POSITION_VELOCITY         = 0x0008,
        POSE_VALIDITY_ORIENTATION_ACCELERATION  = 0x0010,
        POSE_VALIDITY_POSITION_ACCELERATION     = 0x0020,
        POSE_VALIDITY_COORDINATES   = POSE_VALIDITY_ORIENTATION | POSE_VALIDITY_POSITION,
        POSE_VALIDITY_VELOCITY      = POSE_VALIDITY_ORIENTATION_VELOCITY | POSE_VALIDITY_POSITION_VELOCITY,
        POSE_VALIDITY_ACCELERATION  = POSE_VALIDITY_ORIENTATION_ACCELERATION | POSE_VALIDITY_POSITION_ACCELERATION,
        POSE_VALIDITY_ALL           = POSE_VALIDITY_COORDINATES | POSE_VALIDITY_VELOCITY | POSE_VALIDITY_ACCELERATION,
    };
    using POSE_VALIDITY_FLAGS = uint32_t;

    // -------------------------------------------------------------------------
    // 6DoF Pose — position + orientation + velocity + acceleration
    // AMD: ssdk::ctls::CtlPose
    // -------------------------------------------------------------------------
    struct CtlPose
    {
        uint64_t            id = 0;
        POSE_VALIDITY_FLAGS validity = POSE_VALIDITY_NONE;

        Float3D             position;
        Float4D             orientation;        // Quaternion (x, y, z, w)

        Float3D             positionVelocity;
        Float3D             orientationVelocity;
        Float3D             positionAcceleration;
        Float3D             orientationAcceleration;
    };

    // -------------------------------------------------------------------------
    // Virtual game-controller target policy and negotiated profile.
    //
    // GamepadTargetType is an operator policy, never browser input. The browser
    // supplies only the privacy-minimised source class below. A session lease
    // resolves the policy to a concrete ControllerTargetProfile after the host
    // provider has created that target successfully.
    //
    // DualSense is a first-class target. AUTO maps each detected source class
    // onto the matching native HID identity (Xbox, DualShock 4, DualSense).
    // DS4 compatibility is an explicit labelled DualSense fallback only.
    // -------------------------------------------------------------------------
    enum class GamepadTargetType : int32_t
    {
        AUTO        = 0,
        XBOX360     = 1,
        DUALSHOCK4  = 2,
        DUALSENSE   = 3
    };

    // GENERIC_HID is the NimbusPlay generic HID game pad exposed by the Nimbuzz
    // UMDF driver: a NimbusPlay-owned device with its own vendor identity. It
    // is not a re-badged Xbox, DualShock 4, or DualSense controller, and it
    // carries no PlayStation or Microsoft device identity.
    //
    // DUALSENSE is a DualSense-shaped USB HID target (report 0x01, 64 bytes).
    // The Windows UMDF DualSense profile presents guest VID/PID 054C:0CE6 so
    // games that bind DualSense see a PS5 controller rather than ViGEm DS4.
    //
    // XBOX360 is Xbox-shaped: ViGEm XInput Xbox 360 first, native HID
    // (045E:028E) if ViGEm is missing. DUALSHOCK4 is DualShock 4 USB HID
    // (054C:05C4) via UMDF, otherwise ViGEm DS4.
    enum class ControllerTargetProfile : uint8_t
    {
        NONE        = 0,
        XBOX360     = 1,
        DUALSHOCK4  = 2,
        GENERIC_HID = 3,
        DUALSENSE   = 4
    };

    // Browser source classification is advisory and ephemeral. It is not
    // authentication and no raw Gamepad.id, VID/PID, serial, HID path, or report
    // is ever sent or retained by this protocol.
    //
    // Values 0..3 intentionally preserve the pre-negotiation family extension.
    // GENERIC covers a standard-mapped device whose local classifier has no
    // trusted family match; it is not an implicit request for Xbox emulation.
    enum class GamepadPhysicalFamily : uint8_t
    {
        UNKNOWN         = 0,
        XBOX            = 1,
        DUALSHOCK4      = 2,
        DUALSENSE       = 3,
        GENERIC         = 4
    };
    using ControllerSourceClass = GamepadPhysicalFamily;

    // Fixed result codes carried by the attachment acknowledgement. Accepted
    // codes describe the actual created target, while rejected codes never
    // permit gamepad input for that lease.
    //
    // Codes 6..9 name the source family that reached the generic HID game pad,
    // so a lease records which mapping happened instead of reporting a single
    // anonymous success. None of them asserts a first-party device identity.
    enum class ControllerAttachmentResult : uint8_t
    {
        ACCEPTED_X360                 = 1,
        ACCEPTED_DS4                  = 2,
        DS4_COMPATIBILITY             = 3,
        GENERIC_X360_COMPATIBILITY    = 4,
        LEGACY_X360_COMPATIBILITY     = 5,
        ACCEPTED_GENERIC_HID          = 6,
        XBOX_GENERIC_HID_COMPATIBILITY      = 7,
        DS4_GENERIC_HID_COMPATIBILITY       = 8,
        DUALSENSE_GENERIC_HID_COMPATIBILITY = 9,
        ACCEPTED_DUALSENSE            = 10,

        REJECTED_PROTOCOL             = 64,
        REJECTED_CAPABILITIES         = 65,
        REJECTED_SOURCE               = 66,
        REJECTED_POLICY               = 67,
        REJECTED_SLOT_IN_USE          = 68,
        REJECTED_REATTACH_REQUIRED    = 69,
        REJECTED_PROVIDER_UNAVAILABLE = 70,
        REJECTED_STALE_SEQUENCE       = 71,
        REJECTED_SESSION              = 72
    };

    enum class GenericGamepadPolicy : uint8_t
    {
        REJECT = 0,
        X360_COMPATIBILITY = 1
    };

    // Legacy clients had no attachment acknowledgement, source class, or
    // capability declaration. This explicit policy keeps their historical X360
    // path functional without treating modern known PlayStation sources as Xbox.
    enum class LegacyGamepadPolicy : uint8_t
    {
        REJECT = 0,
        X360_COMPATIBILITY = 1
    };

    // Operator gate for the generic HID game pad. DISABLED is the shipping
    // value: the Nimbuzz UMDF driver is neither signed nor installed, so no
    // session may reach that target until an operator turns it on deliberately
    // and the provider is compiled in (NSDK_ENABLE_NIMBUZZ_GENERIC_HID).
    enum class GenericHidTargetPolicy : uint8_t
    {
        DISABLED             = 0,
        GENERIC_SOURCES_ONLY = 1,
        ALL_SOURCES          = 2
    };

    // Features a physical source class has that the streamed semantic contract
    // cannot deliver to the guest. A lease records this instead of dropping the
    // difference silently, so an operator can see what a mapping gave up.
    enum ControllerCapabilityLossBits : uint32_t
    {
        CAPABILITY_LOSS_NONE              = 0x0000,
        CAPABILITY_LOSS_RUMBLE            = 0x0001,
        CAPABILITY_LOSS_ADVANCED_HAPTICS  = 0x0002,
        CAPABILITY_LOSS_ADAPTIVE_TRIGGERS = 0x0004,
        CAPABILITY_LOSS_TOUCHPAD          = 0x0008,
        CAPABILITY_LOSS_MOTION            = 0x0010,
        CAPABILITY_LOSS_PLAYER_LIGHTS     = 0x0020
    };
    using ControllerCapabilityLoss = uint32_t;

    // -------------------------------------------------------------------------
    // Size struct for screen resolution
    // -------------------------------------------------------------------------
    struct Size { int32_t width = 0; int32_t height = 0; };
    struct Point { int32_t x = 0; int32_t y = 0; };

} // namespace nsdk::ctls
