/*
 * NimbusStream SDK — Base Message Class
 *
 * AMD reference: sdk/transports/transport-amd/messages/Message.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's Message.h defines:
 *   - Message base class with opcode, JSON serialization via AMF JSONParser
 *   - GetSendData/GetSendSize for wire transmission
 *   - ParseBuffer for deserialization (opcode byte + JSON payload)
 *
 * NimbusStream changes:
 *   - JSONParser → nlohmann/json (header-only, no AMF dependency)
 *   - Same wire format: [opcode byte][JSON payload]
 *   - Same class hierarchy, same virtual FromJSON pattern
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <cstdint>

namespace nsdk::transport_nimbus
{
    class Message
    {
    public:
        inline uint8_t GetOpCode() const noexcept { return m_OpCode; }

        virtual const void* GetSendData() const noexcept { return m_Data.c_str(); }
        virtual size_t GetSendSize() const noexcept { return m_Data.length(); }

        bool ParseBuffer(const void* data, size_t size);

    protected:
        Message();
        Message(uint8_t opcode);

        virtual bool FromJSON(const nlohmann::json& root) = 0;

    protected:
        uint8_t     m_OpCode = 0;
        std::string m_Data;
    };

} // namespace nsdk::transport_nimbus
