/*
 * NimbusStream SDK — Generic Message
 * AMD ref: messages/service/GenericMessage.cpp (63 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Extensible generic message envelope for service-level communication.
 * Carries a string message payload in JSON format.
 * Used for sensor start/stop commands and other extensible messages.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "GenericMessage.h"
#include "../../Channels.h"

namespace nsdk::transport_nimbus
{
    const char* START_SENSOR = "StartSensor";
    const char* STOP_SENSOR  = "StopSensor";

    GenericMessage::GenericMessage()
    {
    }

    GenericMessage::GenericMessage(const std::string& message)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::TRACKABLE_DEVICE_CAPS))
        , m_Message(message)
    {
        nlohmann::json root;
        root["Message"] = message;

        std::string jsonStr = root.dump();
        m_Data += jsonStr;
    }

    bool GenericMessage::FromJSON(const nlohmann::json& root)
    {
        bool result = false;
        if (root.contains("Message"))
        {
            m_Message = root["Message"].get<std::string>();
            result = true;
        }
        return result;
    }

} // namespace nsdk::transport_nimbus
