/*
 * NimbusStream SDK — Input Event Binary Serializer Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "InputSerializer.h"
#include <cstring>

namespace nsdk::ctls
{
    void InputSerializer::WriteU8(std::vector<uint8_t>& buf, uint8_t v) { buf.push_back(v); }
    void InputSerializer::WriteU16(std::vector<uint8_t>& buf, uint16_t v) { buf.push_back(v & 0xFF); buf.push_back((v >> 8) & 0xFF); }
    void InputSerializer::WriteU32(std::vector<uint8_t>& buf, uint32_t v) { for (int i = 0; i < 4; ++i) buf.push_back((v >> (i * 8)) & 0xFF); }
    void InputSerializer::WriteU64(std::vector<uint8_t>& buf, uint64_t v) { for (int i = 0; i < 8; ++i) buf.push_back((v >> (i * 8)) & 0xFF); }

    void InputSerializer::WriteFloat(std::vector<uint8_t>& buf, float v)
    {
        uint32_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        WriteU32(buf, bits);
    }

    void InputSerializer::WriteString(std::vector<uint8_t>& buf, const char* str)
    {
        uint16_t len = static_cast<uint16_t>(std::strlen(str));
        WriteU16(buf, len);
        buf.insert(buf.end(), str, str + len);
    }

    std::vector<uint8_t> InputSerializer::SerializeCtlEvent(const char* eventID, const CtlEvent& event)
    {
        std::vector<uint8_t> buf;
        buf.reserve(64);

        WriteString(buf, eventID);
        WriteU64(buf, event.flags);

        // Type tag + value
        std::visit([&buf](auto&& val) {
            using T = std::decay_t<decltype(val)>;
            if constexpr (std::is_same_v<T, std::monostate>)
                WriteU8(buf, 0);
            else if constexpr (std::is_same_v<T, bool>)
                { WriteU8(buf, 1); WriteU8(buf, val ? 1 : 0); }
            else if constexpr (std::is_same_v<T, int64_t>)
                { WriteU8(buf, 2); WriteU64(buf, static_cast<uint64_t>(val)); }
            else if constexpr (std::is_same_v<T, float>)
                { WriteU8(buf, 3); WriteFloat(buf, val); }
            else if constexpr (std::is_same_v<T, Float2D>)
                { WriteU8(buf, 4); WriteFloat(buf, val.x); WriteFloat(buf, val.y); }
            else if constexpr (std::is_same_v<T, Float3D>)
                { WriteU8(buf, 5); WriteFloat(buf, val.x); WriteFloat(buf, val.y); WriteFloat(buf, val.z); }
            else if constexpr (std::is_same_v<T, Float4D>)
                { WriteU8(buf, 6); WriteFloat(buf, val.x); WriteFloat(buf, val.y); WriteFloat(buf, val.z); WriteFloat(buf, val.w); }
        }, event.value);

        return buf;
    }

    std::vector<uint8_t> InputSerializer::SerializeTouchEvent(const TouchEvent& event)
    {
        return event.Serialize();
    }

} // namespace nsdk::ctls
