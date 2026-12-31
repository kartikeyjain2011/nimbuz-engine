/*
 * NimbusStream SDK — Input Event Binary Deserializer
 * Namespace: nsdk::ctls
 *
 * Deserializes byte buffers back to CtlEvent and TouchEvent.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerTypes.h"
#include "TouchEvent.h"
#include <vector>
#include <string>
#include <cstdint>

namespace nsdk::ctls
{
    class InputDeserializer
    {
    public:
        struct CtlEventPacket
        {
            std::string eventID;
            CtlEvent    event;
        };

        static bool DeserializeCtlEvent(const uint8_t* data, size_t size, CtlEventPacket& out);
        static TouchEvent DeserializeTouchEvent(const uint8_t* data, size_t size);

    private:
        static uint8_t  ReadU8(const uint8_t*& p, const uint8_t* end);
        static uint16_t ReadU16(const uint8_t*& p, const uint8_t* end);
        static uint32_t ReadU32(const uint8_t*& p, const uint8_t* end);
        static uint64_t ReadU64(const uint8_t*& p, const uint8_t* end);
        static float    ReadFloat(const uint8_t*& p, const uint8_t* end);
        static std::string ReadString(const uint8_t*& p, const uint8_t* end);
    };

} // namespace nsdk::ctls
