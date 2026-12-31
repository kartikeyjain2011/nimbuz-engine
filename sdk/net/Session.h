/*
 * NimbusStream SDK — Streaming Session
 * AMD ref: sdk/net/Session.h (ssdk::net::Session)
 * Namespace: nsdk::net
 *
 * Represents a single streaming session between server and client.
 * Tracks session state, authentication token, and connection metadata.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <string>
#include <memory>
#include <chrono>
#include <mutex>

namespace nsdk::net
{
    class Session
    {
    public:
        typedef std::shared_ptr<Session>        Ptr;
        typedef uint64_t                        Handle;

        static constexpr Handle INVALID_HANDLE = 0;

        // Compatibility with AMD's net::Session::Result
        enum class Result
        {
            OK,
            FAIL,
            TIMEOUT,
            RECEIVE_FAILED,
            CONNECTION_TERMINATED
        };

        enum class State
        {
            CREATED,
            AUTHENTICATING,
            CONNECTED,
            STREAMING,
            PAUSED,
            DISCONNECTING,
            DISCONNECTED
        };

        Session();
        explicit Session(Handle handle);
        ~Session();

        // Prevent copy
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        // ── Lifecycle ────────────────────────────────────────────────────────

        /// Transition to a new state. Returns false if transition is invalid.
        bool SetState(State newState);

        /// Get current session state.
        State GetState() const;

        /// Check if session is in an active state (CONNECTED or STREAMING).
        bool IsActive() const;

        // ── Identity ─────────────────────────────────────────────────────────

        Handle GetHandle() const noexcept { return m_Handle; }

        void SetAuthToken(const std::string& token);
        const std::string& GetAuthToken() const;

        void SetClientID(const std::string& clientID);
        const std::string& GetClientID() const;

        void SetClientAddress(const std::string& address);
        const std::string& GetClientAddress() const;

        // ── Timestamps ───────────────────────────────────────────────────────

        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        TimePoint GetCreatedTime() const noexcept { return m_CreatedTime; }
        TimePoint GetLastActivityTime() const;
        void UpdateActivity();

        /// Duration since creation in seconds.
        double GetDurationSeconds() const;

        /// Duration since last activity in seconds.
        double GetIdleSeconds() const;

    private:
        Handle          m_Handle            = INVALID_HANDLE;
        State           m_State             = State::CREATED;
        std::string     m_AuthToken;
        std::string     m_ClientID;
        std::string     m_ClientAddress;
        TimePoint       m_CreatedTime;
        TimePoint       m_LastActivityTime;
        mutable std::recursive_mutex m_Guard;
    };

} // namespace nsdk::net
