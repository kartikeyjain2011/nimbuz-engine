/*
 * NimbusStream SDK — Controller & Pose Implementations
 *
 * File #010
 * AMD reference: (no Controller.cpp in transport-common — Pose ctors are inline in AMD)
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD does not have a separate Controller.cpp in transport-common.
 * The Pose constructors in AMD's Controller.h use AMFFloatPoint3D and
 * AMFFloatVector4D types. We provide out-of-line definitions here to
 * keep the header clean and match the pattern of Video.cpp / Audio.cpp.
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "Controller.h"

namespace nsdk::transport_common
{
    Pose::Pose(int64_t id, const NFloatVector4D& orientation) :
        m_ID(id),
        m_Validity(VALIDITY_ORIENTATION),
        m_Orientation(orientation)
    {
    }

    Pose::Pose(int64_t id, const NFloatPoint3D& position) :
        m_ID(id),
        m_Validity(VALIDITY_POSITION),
        m_Position(position)
    {
    }

    Pose::Pose(int64_t id, const NFloatVector4D& orientation, const NFloatPoint3D& position) :
        m_ID(id),
        m_Validity(VALIDITY_COORDINATES),
        m_Position(position),
        m_Orientation(orientation)
    {
    }

    Pose::Pose(int64_t id, const NFloatVector4D& orientation, const NFloatPoint3D& position,
               const NFloatPoint3D& orientationVelocity, const NFloatPoint3D& orientationAccel,
               const NFloatPoint3D& positionVelocity, const NFloatPoint3D& positionAccel) :
        m_ID(id),
        m_Validity(VALIDITY_ALL),
        m_Position(position),
        m_Orientation(orientation),
        m_PositionVelocity(positionVelocity),
        m_OrientationVelocity(orientationVelocity),
        m_PositionAcceleration(positionAccel),
        m_OrientationAcceleration(orientationAccel)
    {
    }

} // namespace nsdk::transport_common
