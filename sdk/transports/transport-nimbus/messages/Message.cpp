/*
 * NimbusStream SDK — Base Message Implementation
 *
 * AMD reference: sdk/transports/transport-amd/messages/Message.cpp
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * Wire format: [1 byte opcode][JSON payload string]
 * AMD uses JSONParser for JSON parsing; we use nlohmann/json.
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "Message.h"

namespace nsdk::transport_nimbus
{
    Message::Message()
    {
    }

    Message::Message(uint8_t opcode) :
        m_OpCode(opcode)
    {
        m_Data.resize(1);
        *reinterpret_cast<uint8_t*>(&m_Data[0]) = opcode;
    }

    bool Message::ParseBuffer(const void* data, size_t size)
    {
        bool result = true;
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        m_OpCode = bytes[0];

        if (size > 1)
        {
            std::string jsonStr(reinterpret_cast<const char*>(bytes + 1), size - 1);

            try
            {
                nlohmann::json root = nlohmann::json::parse(jsonStr);
                result = FromJSON(root);
            }
            catch (const nlohmann::json::exception&)
            {
                result = false;
            }
        }
        return result;
    }

} // namespace nsdk::transport_nimbus
