/*
 * NimbusStream SDK — Client Touch Event Implementation
 * AMD ref: controllers/client/TouchEvent.cpp
 * Namespace: nsdk::ctls
 *
 * AMD's client TouchEvent.cpp has full JSON serialization (ToJson/FromJson)
 * using AMFInterfaceJSONSerializable. We provide equivalent JSON-compatible
 * serialization using a simple key-value format, plus the binary serialization
 * from the parent TouchEvent.cpp.
 *
 * JSON format (for debug/logging/interop):
 *   {"action":0,"time":12345,"pointers":[{"id":0,"x":0.5,"y":0.5},...]}
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TouchEvent.h"
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdlib>

namespace nsdk::ctls
{
    // =========================================================================
    // ToJsonString — serialize touch event to JSON string
    // AMD: ToJson(parser, node) using AMF JSON parser
    // We use a simple string builder for zero-dependency JSON output
    // =========================================================================
    std::string TouchEvent::ToJsonString() const
    {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(6);

        oss << "{\"action\":" << m_Action
            << ",\"time\":" << m_Time
            << ",\"pointers\":[";

        for (size_t i = 0; i < m_Pointers.size(); ++i)
        {
            if (i > 0) oss << ",";
            oss << "{\"id\":" << m_Pointers[i].id
                << ",\"x\":" << m_Pointers[i].x
                << ",\"y\":" << m_Pointers[i].y
                << "}";
        }

        oss << "]}";
        return oss.str();
    }

    // =========================================================================
    // FromJsonString — deserialize touch event from JSON string
    // AMD: FromJson(node) using AMF JSON parser
    // We use simple string parsing for zero-dependency JSON input
    // =========================================================================
    TouchEvent TouchEvent::FromJsonString(const std::string& json)
    {
        TouchEvent event;

        // Parse action
        auto actionPos = json.find("\"action\":");
        if (actionPos != std::string::npos)
        {
            event.m_Action = std::atoi(json.c_str() + actionPos + 9);
        }

        // Parse time
        auto timePos = json.find("\"time\":");
        if (timePos != std::string::npos)
        {
            event.m_Time = std::atoll(json.c_str() + timePos + 7);
        }

        // Parse pointers array
        auto pointersPos = json.find("\"pointers\":[");
        if (pointersPos != std::string::npos)
        {
            size_t searchStart = pointersPos + 12;
            while (true)
            {
                auto objStart = json.find("{\"id\":", searchStart);
                if (objStart == std::string::npos) break;

                Pointer p;

                // Parse id
                auto idStart = objStart + 6;
                p.id = std::atoi(json.c_str() + idStart);

                // Parse x
                auto xPos = json.find("\"x\":", objStart);
                if (xPos != std::string::npos)
                    p.x = static_cast<float>(std::atof(json.c_str() + xPos + 4));

                // Parse y
                auto yPos = json.find("\"y\":", objStart);
                if (yPos != std::string::npos)
                    p.y = static_cast<float>(std::atof(json.c_str() + yPos + 4));

                event.m_Pointers.push_back(p);

                auto objEnd = json.find("}", objStart);
                if (objEnd == std::string::npos) break;
                searchStart = objEnd + 1;
            }
        }

        return event;
    }

} // namespace nsdk::ctls
