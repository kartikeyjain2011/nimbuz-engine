/*
 * NimbusStream SDK — Input Event Binary Serializer
 * Namespace: nsdk::ctls
 *
 * Serializes CtlEvent and TouchEvent to compact binary buffers for transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerTypes.h"
#include "TouchEvent.h"
#include <vector>
#include <cstdint>

namespace nsdk::ctls
{
    class InputSerializer
    {
    public:
        static std::vector<uint8_t> SerializeCtlEvent(const char* eventID, const CtlEvent& event);
        static std::vector<uint8_t> SerializeTouchEvent(const TouchEvent& event);

    private:
        static void WriteU8(std::vector<uint8_t>& buf, uint8_t v);
        static void WriteU16(std::vector<uint8_t>& buf, uint16_t v);
        static void WriteU32(std::vector<uint8_t>& buf, uint32_t v);
        static void WriteU64(std::vector<uint8_t>& buf, uint64_t v);
        static void WriteFloat(std::vector<uint8_t>& buf, float v);
        static void WriteString(std::vector<uint8_t>& buf, const char* str);
    };

} // namespace nsdk::ctls
