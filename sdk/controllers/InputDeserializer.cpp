/*
 * NimbusStream SDK — Input Event Binary Deserializer Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "InputDeserializer.h"
#include <cstring>
#include <stdexcept>

namespace nsdk::ctls
{
    uint8_t InputDeserializer::ReadU8(const uint8_t*& p, const uint8_t* end)
    {
        if (p >= end) return 0;
        return *p++;
    }

    uint16_t InputDeserializer::ReadU16(const uint8_t*& p, const uint8_t* end)
    {
        if (p + 2 > end) return 0;
        uint16_t v = p[0] | (static_cast<uint16_t>(p[1]) << 8);
        p += 2;
        return v;
    }

    uint32_t InputDeserializer::ReadU32(const uint8_t*& p, const uint8_t* end)
    {
        if (p + 4 > end) return 0;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(p[i]) << (i * 8);
        p += 4;
        return v;
    }

    uint64_t InputDeserializer::ReadU64(const uint8_t*& p, const uint8_t* end)
    {
        if (p + 8 > end) return 0;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (i * 8);
        p += 8;
        return v;
    }

    float InputDeserializer::ReadFloat(const uint8_t*& p, const uint8_t* end)
    {
        uint32_t bits = ReadU32(p, end);
        float v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }

    std::string InputDeserializer::ReadString(const uint8_t*& p, const uint8_t* end)
    {
        uint16_t len = ReadU16(p, end);
        if (p + len > end) return {};
        std::string s(reinterpret_cast<const char*>(p), len);
        p += len;
        return s;
    }

    bool InputDeserializer::DeserializeCtlEvent(const uint8_t* data, size_t size, CtlEventPacket& out)
    {
        const uint8_t* p = data;
        const uint8_t* end = data + size;

        out.eventID = ReadString(p, end);
        out.event.flags = ReadU64(p, end);

        uint8_t typeTag = ReadU8(p, end);
        switch (typeTag)
        {
        case 0: out.event.value = std::monostate{}; break;
        case 1: out.event.value = (ReadU8(p, end) != 0); break;
        case 2: out.event.value = static_cast<int64_t>(ReadU64(p, end)); break;
        case 3: out.event.value = ReadFloat(p, end); break;
        case 4: { float x = ReadFloat(p, end); float y = ReadFloat(p, end); out.event.value = Float2D{x, y}; break; }
        case 5: { float x = ReadFloat(p, end); float y = ReadFloat(p, end); float z = ReadFloat(p, end); out.event.value = Float3D{x, y, z}; break; }
        case 6: { float x = ReadFloat(p, end); float y = ReadFloat(p, end); float z = ReadFloat(p, end); float w = ReadFloat(p, end); out.event.value = Float4D{x, y, z, w}; break; }
        default: return false;
        }

        return true;
    }

    TouchEvent InputDeserializer::DeserializeTouchEvent(const uint8_t* data, size_t size)
    {
        return TouchEvent::Deserialize(data, size);
    }

} // namespace nsdk::ctls
