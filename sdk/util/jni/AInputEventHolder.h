/*
 * NimbusStream SDK — AInputEvent RAII Holder (Android)
 * AMD ref: ssdk::util::AInputEventHolder (sdk/util/jni/AInputEventHolder.h)
 * Namespace: nsdk::util
 *
 * RAII wrapper for Android AInputEvent*. On destruction, calls
 * AInputEvent_release (API 31+). Move-only (no copy). Has Detach(),
 * IsEmpty(), operator->, operator*.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include <android/input.h>
#include <memory>

namespace nsdk::util
{
    class AInputEventHolder
    {
    public:
        typedef std::shared_ptr<AInputEventHolder> Ptr;

    public:
        AInputEventHolder() = default;
        explicit AInputEventHolder(const AInputEvent* pInputEvent);
        AInputEventHolder(AInputEventHolder&& other) noexcept;
        AInputEventHolder(const AInputEventHolder& other) = delete;
        ~AInputEventHolder();

        AInputEventHolder& operator=(AInputEventHolder&& other) noexcept;
        AInputEventHolder& operator=(const AInputEventHolder& other) = delete;

        bool operator==(const AInputEventHolder& other) const noexcept;
        inline bool operator!=(const AInputEventHolder& other) const noexcept { return !operator==(other); }

        bool operator==(const AInputEvent* pInputEvent) const noexcept { return m_pInputEvent == pInputEvent; }
        inline bool operator!=(const AInputEvent* pInputEvent) const noexcept { return !operator==(pInputEvent); }

        inline const AInputEvent* operator->() const noexcept { return m_pInputEvent; }
        inline const AInputEvent* operator*() const noexcept { return m_pInputEvent; }

        inline bool IsEmpty() const noexcept { return m_pInputEvent == nullptr; }

        /// Release ownership without calling AInputEvent_release.
        const AInputEvent* Detach() noexcept;

    private:
        const AInputEvent* m_pInputEvent = nullptr;
    };

} // namespace nsdk::util

#endif // __ANDROID__
