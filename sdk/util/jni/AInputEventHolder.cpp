/*
 * NimbusStream SDK — AInputEvent RAII Holder (Implementation)
 * AMD ref: ssdk::util::AInputEventHolder (sdk/util/jni/AInputEventHolder.cpp)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "AInputEventHolder.h"

namespace nsdk::util
{
    AInputEventHolder::AInputEventHolder(const AInputEvent* pInputEvent)
        : m_pInputEvent(pInputEvent)
    {
    }

    AInputEventHolder::AInputEventHolder(AInputEventHolder&& other) noexcept
    {
        m_pInputEvent = other.m_pInputEvent;
        other.m_pInputEvent = nullptr;
    }

    AInputEventHolder::~AInputEventHolder()
    {
#if __ANDROID_API__ >= 31
        if (m_pInputEvent != nullptr)
        {
            AInputEvent_release(m_pInputEvent);
        }
#endif
    }

    AInputEventHolder& AInputEventHolder::operator=(AInputEventHolder&& other) noexcept
    {
#if __ANDROID_API__ >= 31
        if (m_pInputEvent != nullptr)
        {
            AInputEvent_release(m_pInputEvent);
        }
#endif
        m_pInputEvent = other.m_pInputEvent;
        other.m_pInputEvent = nullptr;
        return *this;
    }

    bool AInputEventHolder::operator==(const AInputEventHolder& other) const noexcept
    {
        return m_pInputEvent == other.m_pInputEvent;
    }

    const AInputEvent* AInputEventHolder::Detach() noexcept
    {
        const AInputEvent* p = m_pInputEvent;
        m_pInputEvent = nullptr;
        return p;
    }

} // namespace nsdk::util

#endif // __ANDROID__
