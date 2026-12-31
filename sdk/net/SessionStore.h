/*
 * NimbusStream SDK — Session Store
 * AMD ref: sdk/net/SessionManager.h (ssdk::net::SessionManager)
 * Namespace: nsdk::net
 *
 * Thread-safe session storage with CRUD operations, expiry cleanup,
 * and max-session enforcement. Manages the lifecycle of all active
 * streaming sessions.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Session.h"

#include <unordered_map>
#include <vector>
#include <functional>
#include <mutex>
#include <atomic>

namespace nsdk::net
{
    class SessionStore
    {
    public:
        typedef std::shared_ptr<SessionStore> Ptr;

        /// Callback invoked when a session is removed (disconnected/expired).
        using SessionRemovedCallback = std::function<void(Session::Handle)>;

        explicit SessionStore(uint32_t maxSessions = 16);
        ~SessionStore();

        // Prevent copy
        SessionStore(const SessionStore&) = delete;
        SessionStore& operator=(const SessionStore&) = delete;

        // ── CRUD ─────────────────────────────────────────────────────────────

        /// Create a new session. Returns INVALID_HANDLE if max sessions reached.
        Session::Handle CreateSession();

        /// Get a session by handle. Returns nullptr if not found.
        Session::Ptr GetSession(Session::Handle handle) const;

        /// Remove a session by handle. Returns false if not found.
        bool RemoveSession(Session::Handle handle);

        /// Get all active session handles.
        std::vector<Session::Handle> GetActiveSessions() const;

        /// Get current session count.
        uint32_t GetSessionCount() const;

        /// Check if a session exists.
        bool HasSession(Session::Handle handle) const;

        // ── Maintenance ──────────────────────────────────────────────────────

        /// Remove sessions that have been idle longer than `maxIdleSeconds`.
        /// Returns the number of sessions removed.
        uint32_t CleanupExpiredSessions(double maxIdleSeconds);

        /// Remove all sessions.
        void Clear();

        // ── Configuration ────────────────────────────────────────────────────

        void SetMaxSessions(uint32_t max);
        uint32_t GetMaxSessions() const noexcept { return m_MaxSessions; }

        /// Set callback for session removal notifications.
        void SetSessionRemovedCallback(SessionRemovedCallback callback);

    private:
        Session::Handle GenerateHandle();

        std::unordered_map<Session::Handle, Session::Ptr> m_Sessions;
        uint32_t                    m_MaxSessions;
        std::atomic<uint64_t>       m_NextHandle{1};
        SessionRemovedCallback      m_OnSessionRemoved;
        mutable std::recursive_mutex          m_Guard;
    };

} // namespace nsdk::net
