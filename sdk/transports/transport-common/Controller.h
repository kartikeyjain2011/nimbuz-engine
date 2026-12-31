/*
 * NimbusStream SDK — Controller & Pose Types
 *
 * File #009
 * AMD reference: sdk/transports/transport-common/Controller.h
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's Controller.h defines:
 *   - ControllerType enum (UNKNOWN, TRACKABLE_DEVICE, VR_CONTROLLER, MOUSE,
 *     KEYBOARD, GAME_CONTROLLER, TOUCHSCREEN)
 *   - Pose class (orientation quaternion, position, velocity, acceleration)
 *     with validity bitmask and multiple constructors
 *
 * NimbusStream changes:
 *   - AMFFloatPoint3D → nsdk::NFloatPoint3D (defined in CodecDescriptor.h)
 *   - AMFFloatVector4D → nsdk::NFloatVector4D (defined in CodecDescriptor.h)
 *   - ssdk::ctls::CtlEvent → nsdk::NCtlEvent (std::variant-based)
 *   - ssdk::ctls::CTRL_DEVICE_TYPE → nsdk::NCtlDeviceType
 *   - Same class hierarchy, same constructors, same member variables
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "CodecDescriptor.h"

#include <cstdint>
#include <string>
#include <variant>

namespace nsdk
{
    // -------------------------------------------------------------------------
    // NVariant / NCtlEvent — replaces ssdk::ctls::CtlEvent
    //
    // AMD's CtlEvent uses amf::AMFVariantStruct for the value (a tagged union
    // supporting int64, double, bool, string, etc.) plus a flags field.
    //
    // We use std::variant for type-safe event values, covering the same
    // set of types that AMFVariant supports for controller events.
    // -------------------------------------------------------------------------

    // Float types matching nsdk::ctls::Float2D/Float3D for controller events
    struct NFloat2D { float x = 0.0f; float y = 0.0f; };
    struct NFloat3D { float x = 0.0f; float y = 0.0f; float z = 0.0f; };

    using NVariant = std::variant<
        std::monostate,     // empty / unknown
        bool,               // button press/release
        int64_t,            // integer value (key code, axis raw)
        double,             // floating-point value (analog axis, pressure)
        std::string,        // string value (device name, etc.)
        NFloat2D,           // 2D float (mouse pos, joystick, touchpad)
        NFloat3D            // 3D float (haptic: amplitude, frequency, duration)
    >;

    struct NCtlEvent
    {
        NVariant    value;
        uint64_t    flags = 0;
    };

    // -------------------------------------------------------------------------
    // NCtlDeviceType — replaces ssdk::ctls::CTRL_DEVICE_TYPE
    //
    // AMD defines this in controllers/ControllerTypes.h.
    // Same values, same semantics.
    // -------------------------------------------------------------------------

    enum class NCtlDeviceType
    {
        UNKNOWN         = 0,
        DISPLAY         = 1,
        VR_CONTROLLER   = 2,
        MOUSE           = 3,
        KEYBOARD        = 4,
        GAME_CONTROLLER = 5,
        TOUCHSCREEN     = 6
    };

} // namespace nsdk

namespace nsdk::transport_common
{
    // -------------------------------------------------------------------------
    // ControllerType — type of input controller
    //
    // AMD: ssdk::transport_common::ControllerType
    //   - UNKNOWN, TRACKABLE_DEVICE, VR_CONTROLLER, MOUSE, KEYBOARD,
    //     GAME_CONTROLLER, TOUCHSCREEN
    //
    // Same enum values, same order.
    // -------------------------------------------------------------------------

    enum class ControllerType
    {
        UNKNOWN             = 0,
        DISPLAY             = 1,    //  HMD display, matches NCtlDeviceType::DISPLAY
        TRACKABLE_DEVICE    = 8,    //  HMD, head tracker, anything that tracks its position/orientation in space on its own
        VR_CONTROLLER       = 2,
        MOUSE               = 3,
        KEYBOARD            = 4,
        GAME_CONTROLLER     = 5,
        TOUCHSCREEN         = 6,
    };

    // -------------------------------------------------------------------------
    // Pose — 6DOF pose with optional velocity and acceleration
    //
    // AMD: ssdk::transport_common::Pose
    //   - Validity bitmask (orientation, position, velocity, acceleration)
    //   - AMFFloatVector4D orientation (quaternion)
    //   - AMFFloatPoint3D position, velocity, acceleration
    //   - Multiple constructors for different combinations
    //   - ID field for device identification
    //
    // We replace AMFFloatPoint3D with NFloatPoint3D and
    // AMFFloatVector4D with NFloatVector4D (defined in CodecDescriptor.h).
    // AMD uses non-static const int members; we use static constexpr for
    // better optimization and no per-instance storage overhead.
    // -------------------------------------------------------------------------

    class Pose
    {
    protected:
        static constexpr int VALIDITY_NONE                      = 0x0000;
        static constexpr int VALIDITY_ORIENTATION               = 0x0001;
        static constexpr int VALIDITY_POSITION                  = 0x0002;
        static constexpr int VALIDITY_ORIENTATION_VELOCITY      = 0x0004;
        static constexpr int VALIDITY_POSITION_VELOCITY         = 0x0008;
        static constexpr int VALIDITY_ORIENTATION_ACCELERATION  = 0x0010;
        static constexpr int VALIDITY_POSITION_ACCELERATION     = 0x0020;
        static constexpr int VALIDITY_COORDINATES               = VALIDITY_ORIENTATION | VALIDITY_POSITION;
        static constexpr int VALIDITY_VELOCITY                  = VALIDITY_ORIENTATION_VELOCITY | VALIDITY_POSITION_VELOCITY;
        static constexpr int VALIDITY_ACCELERATION              = VALIDITY_ORIENTATION_ACCELERATION | VALIDITY_POSITION_ACCELERATION;
        static constexpr int VALIDITY_ALL                       = VALIDITY_COORDINATES | VALIDITY_VELOCITY | VALIDITY_ACCELERATION;

    public:
        Pose() = default;
        explicit Pose(int64_t id, const NFloatVector4D& orientation);
        explicit Pose(int64_t id, const NFloatPoint3D& position);
        explicit Pose(int64_t id, const NFloatVector4D& orientation, const NFloatPoint3D& position);
        explicit Pose(int64_t id, const NFloatVector4D& orientation, const NFloatPoint3D& position,
                      const NFloatPoint3D& orientationVelocity, const NFloatPoint3D& orientationAccel,
                      const NFloatPoint3D& positionVelocity, const NFloatPoint3D& positionAccel);

        inline bool IsPosition() const noexcept { return (m_Validity & VALIDITY_POSITION) != 0; }
        inline const NFloatPoint3D& GetPosition() const noexcept { return m_Position; }

        inline bool IsPositionVelocity() const noexcept { return (m_Validity & VALIDITY_POSITION_VELOCITY) != 0; }
        inline const NFloatPoint3D& GetPositionVelocity() const noexcept { return m_PositionVelocity; }

        inline bool IsPositionAcceleration() const noexcept { return (m_Validity & VALIDITY_POSITION_ACCELERATION) != 0; }
        inline const NFloatPoint3D& GetPositionAcceleration() const noexcept { return m_PositionAcceleration; }

        inline bool IsOrientation() const noexcept { return (m_Validity & VALIDITY_ORIENTATION) != 0; }
        inline const NFloatVector4D& GetOrientation() const noexcept { return m_Orientation; }

        inline bool IsOrientationVelocity() const noexcept { return (m_Validity & VALIDITY_ORIENTATION_VELOCITY) != 0; }
        inline const NFloatPoint3D& GetOrientationVelocity() const noexcept { return m_OrientationVelocity; }

        inline bool IsOrientationAcceleration() const noexcept { return (m_Validity & VALIDITY_ORIENTATION_ACCELERATION) != 0; }
        inline const NFloatPoint3D& GetOrientationAcceleration() const noexcept { return m_OrientationAcceleration; }

        inline int64_t GetID() const noexcept { return m_ID; }

    private:
        int64_t             m_ID                        = 0;
        int                 m_Validity                  = VALIDITY_NONE;

        NFloatPoint3D       m_Position                  = {};
        NFloatVector4D      m_Orientation               = {};

        NFloatPoint3D       m_PositionVelocity          = {};
        NFloatPoint3D       m_OrientationVelocity       = {};
        NFloatPoint3D       m_PositionAcceleration      = {};
        NFloatPoint3D       m_OrientationAcceleration   = {};
    };

} // namespace nsdk::transport_common
