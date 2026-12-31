/*
 * NimbusStream SDK — Touch Event (Implementation)
 * AMD ref: sdk/controllers/TouchEvent.cpp (ssdk::ctls::TouchEvent)
 * Namespace: nsdk::ctls
 *
 * AMD serializes touch events via JSON (AMFInterfaceJSONSerializable).
 * We use compact binary serialization for lower latency over WebRTC DataChannel:
 *   [action:4][time:8][count:4][id:4,x:4,y:4 × count]
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TouchEvent.h"
#include <cstring>

namespace nsdk::ctls
{
    TouchEvent::TouchEvent(int32_t action, int64_t time)
        : m_Action(action)
        , m_Time(time)
    {
    }

    void TouchEvent::AddPointer(int32_t id, float x, float y)
    {
        m_Pointers.push_back({id, x, y});
    }

    std::vector<uint8_t> TouchEvent::Serialize() const
    {
        // Binary format: action(4) + time(8) + pointerCount(4) + [id(4)+x(4)+y(4)] * count
        size_t headerSize = sizeof(int32_t) + sizeof(int64_t) + sizeof(int32_t);
        size_t pointerSize = sizeof(int32_t) + sizeof(float) + sizeof(float);
        size_t totalSize = headerSize + m_Pointers.size() * pointerSize;

        std::vector<uint8_t> buf(totalSize);
        uint8_t* ptr = buf.data();

        std::memcpy(ptr, &m_Action, sizeof(int32_t));
        ptr += sizeof(int32_t);

        std::memcpy(ptr, &m_Time, sizeof(int64_t));
        ptr += sizeof(int64_t);

        int32_t count = static_cast<int32_t>(m_Pointers.size());
        std::memcpy(ptr, &count, sizeof(int32_t));
        ptr += sizeof(int32_t);

        for (const auto& p : m_Pointers)
        {
            std::memcpy(ptr, &p.id, sizeof(int32_t));
            ptr += sizeof(int32_t);
            std::memcpy(ptr, &p.x, sizeof(float));
            ptr += sizeof(float);
            std::memcpy(ptr, &p.y, sizeof(float));
            ptr += sizeof(float);
        }

        return buf;
    }

    TouchEvent TouchEvent::Deserialize(const uint8_t* data, size_t size)
    {
        TouchEvent event;
        if (data == nullptr || size < sizeof(int32_t) + sizeof(int64_t) + sizeof(int32_t))
        {
            return event;
        }

        const uint8_t* ptr = data;

        std::memcpy(&event.m_Action, ptr, sizeof(int32_t));
        ptr += sizeof(int32_t);

        std::memcpy(&event.m_Time, ptr, sizeof(int64_t));
        ptr += sizeof(int64_t);

        int32_t count = 0;
        std::memcpy(&count, ptr, sizeof(int32_t));
        ptr += sizeof(int32_t);

        size_t pointerSize = sizeof(int32_t) + sizeof(float) + sizeof(float);
        size_t remaining = size - (sizeof(int32_t) + sizeof(int64_t) + sizeof(int32_t));

        // Validate count against remaining data
        if (count < 0 || static_cast<size_t>(count) * pointerSize > remaining)
        {
            return event;
        }

        event.m_Pointers.reserve(static_cast<size_t>(count));
        for (int32_t i = 0; i < count; ++i)
        {
            Pointer p;
            std::memcpy(&p.id, ptr, sizeof(int32_t));
            ptr += sizeof(int32_t);
            std::memcpy(&p.x, ptr, sizeof(float));
            ptr += sizeof(float);
            std::memcpy(&p.y, ptr, sizeof(float));
            ptr += sizeof(float);
            event.m_Pointers.push_back(p);
        }

        return event;
    }

} // namespace nsdk::ctls
