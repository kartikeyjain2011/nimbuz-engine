/*
 * NimbusStream SDK — Streaming Session (Implementation)
 * AMD ref: sdk/net/Session.cpp (ssdk::net::Session)
 * Namespace: nsdk::net
 *
 * Session lifecycle management with state machine, auth token,
 * and activity tracking for idle timeout detection.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Session.h"

namespace nsdk::net
{
    Session::Session()
        : m_CreatedTime(Clock::now())
        , m_LastActivityTime(Clock::now())
    {
    }

    Session::Session(Handle handle)
        : m_Handle(handle)
        , m_CreatedTime(Clock::now())
        , m_LastActivityTime(Clock::now())
    {
    }

    Session::~Session() = default;

    bool Session::SetState(State newState)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Validate state transitions
        switch (m_State)
        {
        case State::CREATED:
            if (newState != State::AUTHENTICATING && newState != State::CONNECTED &&
                newState != State::DISCONNECTED)
                return false;
            break;

        case State::AUTHENTICATING:
            if (newState != State::CONNECTED && newState != State::DISCONNECTED)
                return false;
            break;

        case State::CONNECTED:
            if (newState != State::STREAMING && newState != State::DISCONNECTING &&
                newState != State::DISCONNECTED)
                return false;
            break;

        case State::STREAMING:
            if (newState != State::PAUSED && newState != State::CONNECTED &&
                newState != State::DISCONNECTING && newState != State::DISCONNECTED)
                return false;
            break;

        case State::PAUSED:
            if (newState != State::STREAMING && newState != State::DISCONNECTING &&
                newState != State::DISCONNECTED)
                return false;
            break;

        case State::DISCONNECTING:
            if (newState != State::DISCONNECTED)
                return false;
            break;

        case State::DISCONNECTED:
            return false; // Terminal state
        }

        m_State = newState;
        m_LastActivityTime = Clock::now();
        return true;
    }

    Session::State Session::GetState() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_State;
    }

    bool Session::IsActive() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_State == State::CONNECTED || m_State == State::STREAMING || m_State == State::PAUSED;
    }

    void Session::SetAuthToken(const std::string& token)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_AuthToken = token;
    }

    const std::string& Session::GetAuthToken() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_AuthToken;
    }

    void Session::SetClientID(const std::string& clientID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_ClientID = clientID;
    }

    const std::string& Session::GetClientID() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_ClientID;
    }

    void Session::SetClientAddress(const std::string& address)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_ClientAddress = address;
    }

    const std::string& Session::GetClientAddress() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_ClientAddress;
    }

    Session::TimePoint Session::GetLastActivityTime() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_LastActivityTime;
    }

    void Session::UpdateActivity()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_LastActivityTime = Clock::now();
    }

    double Session::GetDurationSeconds() const
    {
        auto now = Clock::now();
        return std::chrono::duration<double>(now - m_CreatedTime).count();
    }

    double Session::GetIdleSeconds() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto now = Clock::now();
        return std::chrono::duration<double>(now - m_LastActivityTime).count();
    }

} // namespace nsdk::net
