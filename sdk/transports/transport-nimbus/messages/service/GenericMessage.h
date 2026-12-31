/*
 * NimbusStream SDK — Generic Application Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/service/GenericMessage.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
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

#include "transports/transport-nimbus/messages/Message.h"

namespace nsdk::transport_nimbus
{
    extern const char* START_SENSOR;
    extern const char* STOP_SENSOR;

    class GenericMessage : public Message
    {
    public:
        GenericMessage();
        GenericMessage(const std::string& message);
        virtual bool FromJSON(const nlohmann::json& root) override;

        inline const std::string& GetMessage() const noexcept { return m_Message; }

    private:
        std::string m_Message;
    };

} // namespace nsdk::transport_nimbus
