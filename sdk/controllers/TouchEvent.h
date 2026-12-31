/*
 * NimbusStream SDK — Touch Event
 * AMD ref: sdk/controllers/TouchEvent.h (ssdk::ctls::TouchEvent)
 * Namespace: nsdk::ctls
 *
 * Multi-touch event with action type, timestamp, and pointer array.
 * AMD's TouchEvent inherits from AMFInterfaceJSONSerializable for
 * JSON serialization. We use a simple struct with binary serialization.
 *
 * Action codes match Android MotionEvent constants for wire compatibility.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Touch action constants (matching Android MotionEvent)
#define TOUCH_EVENT_ACTION_MASK                 0xFF
#define TOUCH_EVENT_ACTION_DOWN                 0x00
#define TOUCH_EVENT_ACTION_POINTER_DOWN         0x05
#define TOUCH_EVENT_ACTION_MOVE                 0x02
#define TOUCH_EVENT_ACTION_UP                   0x01
#define TOUCH_EVENT_ACTION_POINTER_UP           0x06
#define TOUCH_EVENT_ACTION_POINTER_INDEX_SHIFT  0x08
#define TOUCH_EVENT_ACTION_POINTER_INDEX_MASK   0x0000ff00

namespace nsdk::ctls
{
    class TouchEvent
    {
    public:
        struct Pointer
        {
            int32_t id  = 0;
            float   x   = 0.0f;    // Normalized 0.0-1.0
            float   y   = 0.0f;    // Normalized 0.0-1.0
        };

        TouchEvent() = default;
        TouchEvent(int32_t action, int64_t time);

        void AddPointer(int32_t id, float x, float y);

        inline int32_t GetAction() const { return m_Action; }
        inline int64_t GetTime() const { return m_Time; }
        inline const std::vector<Pointer>& GetPointers() const { return m_Pointers; }
        inline size_t GetPointerCount() const { return m_Pointers.size(); }

        // Binary serialization for transport
        std::vector<uint8_t> Serialize() const;
        static TouchEvent Deserialize(const uint8_t* data, size_t size);

        // JSON serialization (AMD: ToJson/FromJson via AMFInterfaceJSONSerializable)
        std::string ToJsonString() const;
        static TouchEvent FromJsonString(const std::string& json);

    private:
        int32_t                 m_Action    = 0;
        int64_t                 m_Time      = 0;
        std::vector<Pointer>    m_Pointers;
    };

} // namespace nsdk::ctls
