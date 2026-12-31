/*
 * NimbusStream SDK — Client Transport Base Implementation
 *
 * File #004
 * AMD reference: sdk/transports/transport-common/ClientTransport.cpp
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's ClientTransport.cpp is minimal — it only contains the
 * ServerDescriptor constructor that initializes name, url, and description.
 * All other ClientTransport methods are pure virtual (defined in the header).
 *
 * We match AMD's pattern exactly: just the ServerDescriptor constructor.
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "ClientTransport.h"

namespace nsdk::transport_common
{
    ClientTransport::ServerDescriptor::ServerDescriptor(const std::string& name, const std::string& url, const std::string& description) :
        m_Url(url),
        m_Name(name),
        m_Description(description)
    {
    }

} // namespace nsdk::transport_common
