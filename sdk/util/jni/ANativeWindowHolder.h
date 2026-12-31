/*
 * NimbusStream SDK — ANativeWindow RAII Holder (Android)
 * AMD ref: ssdk::util::ANativeWindowHolder (sdk/util/jni/ANativeWindowHolder.h)
 * Namespace: nsdk::util
 *
 * RAII wrapper for Android ANativeWindow*. Calls ANativeWindow_acquire
 * on construction, ANativeWindow_release on destruction. Move-only
 * (no copy). Has Detach(), IsEmpty(), operator->, operator*.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include <android/native_window.h>
#include <memory>

namespace nsdk::util
{
    class ANativeWindowHolder
    {
    public:
        typedef std::shared_ptr<ANativeWindowHolder> Ptr;

    public:
        ANativeWindowHolder() = default;
        explicit ANativeWindowHolder(ANativeWindow* pNativeWindow);
        ANativeWindowHolder(ANativeWindowHolder&& other) noexcept;
        ANativeWindowHolder(const ANativeWindowHolder& other) = delete;
        ~ANativeWindowHolder();

        ANativeWindowHolder& operator=(ANativeWindowHolder&& other) noexcept;
        ANativeWindowHolder& operator=(const ANativeWindowHolder& other) = delete;

        bool operator==(const ANativeWindowHolder& other) const noexcept;
        inline bool operator!=(const ANativeWindowHolder& other) const noexcept { return !operator==(other); }

        bool operator==(const ANativeWindow* pNativeWindow) const noexcept { return m_pNativeWindow == pNativeWindow; }
        inline bool operator!=(const ANativeWindow* pNativeWindow) const noexcept { return !operator==(pNativeWindow); }

        inline ANativeWindow* operator->() const noexcept { return m_pNativeWindow; }
        inline ANativeWindow* operator*() const noexcept { return m_pNativeWindow; }

        inline bool IsEmpty() const noexcept { return m_pNativeWindow == nullptr; }

        /// Release ownership without calling ANativeWindow_release.
        ANativeWindow* Detach() noexcept;

    private:
        ANativeWindow* m_pNativeWindow = nullptr;
    };

} // namespace nsdk::util

#endif // __ANDROID__
