/*
 * NimbusStream SDK — ANativeWindow RAII Holder (Implementation)
 * AMD ref: ssdk::util::ANativeWindowHolder (sdk/util/jni/ANativeWindowHolder.cpp)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "ANativeWindowHolder.h"

namespace nsdk::util
{
    ANativeWindowHolder::ANativeWindowHolder(ANativeWindow* pNativeWindow)
        : m_pNativeWindow(pNativeWindow)
    {
        if (pNativeWindow != nullptr)
        {
            ANativeWindow_acquire(pNativeWindow);
        }
    }

    ANativeWindowHolder::ANativeWindowHolder(ANativeWindowHolder&& other) noexcept
    {
        m_pNativeWindow = other.m_pNativeWindow;
        other.m_pNativeWindow = nullptr;
    }

    ANativeWindowHolder::~ANativeWindowHolder()
    {
        if (m_pNativeWindow != nullptr)
        {
            ANativeWindow_release(m_pNativeWindow);
        }
    }

    ANativeWindowHolder& ANativeWindowHolder::operator=(ANativeWindowHolder&& other) noexcept
    {
        if (m_pNativeWindow != nullptr)
        {
            ANativeWindow_release(m_pNativeWindow);
        }
        m_pNativeWindow = other.m_pNativeWindow;
        other.m_pNativeWindow = nullptr;
        return *this;
    }

    bool ANativeWindowHolder::operator==(const ANativeWindowHolder& other) const noexcept
    {
        return m_pNativeWindow == other.m_pNativeWindow;
    }

    ANativeWindow* ANativeWindowHolder::Detach() noexcept
    {
        ANativeWindow* p = m_pNativeWindow;
        m_pNativeWindow = nullptr;
        return p;
    }

} // namespace nsdk::util

#endif // __ANDROID__
