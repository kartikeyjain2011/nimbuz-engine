/*
 * NimbusStream SDK — Session Store (Implementation)
 * AMD ref: sdk/net/SessionManager.cpp (ssdk::net::SessionManager)
 * Namespace: nsdk::net
 *
 * Thread-safe session storage with handle generation, expiry cleanup,
 * and max-session enforcement.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "SessionStore.h"

#include <algorithm>

namespace nsdk::net
{
    SessionStore::SessionStore(uint32_t maxSessions)
        : m_MaxSessions(maxSessions)
    {
    }

    SessionStore::~SessionStore()
    {
        Clear();
    }

    Session::Handle SessionStore::CreateSession()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Sessions.size() >= m_MaxSessions)
        {
            return Session::INVALID_HANDLE;
        }

        Session::Handle handle = GenerateHandle();
        auto session = std::make_shared<Session>(handle);
        m_Sessions[handle] = session;
        return handle;
    }

    Session::Ptr SessionStore::GetSession(Session::Handle handle) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        auto it = m_Sessions.find(handle);
        if (it != m_Sessions.end())
        {
            return it->second;
        }
        return nullptr;
    }

    bool SessionStore::RemoveSession(Session::Handle handle)
    {
        SessionRemovedCallback callback;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            auto it = m_Sessions.find(handle);
            if (it == m_Sessions.end())
            {
                return false;
            }

            it->second->SetState(Session::State::DISCONNECTED);
            m_Sessions.erase(it);
            callback = m_OnSessionRemoved;
        }

        // Invoke callback outside lock to avoid deadlock
        if (callback)
        {
            callback(handle);
        }

        return true;
    }

    std::vector<Session::Handle> SessionStore::GetActiveSessions() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        std::vector<Session::Handle> handles;
        handles.reserve(m_Sessions.size());

        for (const auto& [handle, session] : m_Sessions)
        {
            if (session->IsActive())
            {
                handles.push_back(handle);
            }
        }

        return handles;
    }

    uint32_t SessionStore::GetSessionCount() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return static_cast<uint32_t>(m_Sessions.size());
    }

    bool SessionStore::HasSession(Session::Handle handle) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Sessions.find(handle) != m_Sessions.end();
    }

    uint32_t SessionStore::CleanupExpiredSessions(double maxIdleSeconds)
    {
        std::vector<Session::Handle> expired;

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            for (const auto& [handle, session] : m_Sessions)
            {
                if (session->GetIdleSeconds() > maxIdleSeconds)
                {
                    expired.push_back(handle);
                }
            }

            // Remove inside the same lock scope to avoid re-acquiring
            for (auto handle : expired)
            {
                auto it = m_Sessions.find(handle);
                if (it != m_Sessions.end())
                {
                    it->second->SetState(Session::State::DISCONNECTED);
                    m_Sessions.erase(it);
                }
            }
        }

        // Invoke callbacks outside lock to avoid deadlock
        if (m_OnSessionRemoved)
        {
            for (auto handle : expired)
            {
                m_OnSessionRemoved(handle);
            }
        }

        return static_cast<uint32_t>(expired.size());
    }

    void SessionStore::Clear()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        for (auto& [handle, session] : m_Sessions)
        {
            session->SetState(Session::State::DISCONNECTED);
        }

        m_Sessions.clear();
    }

    void SessionStore::SetMaxSessions(uint32_t max)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_MaxSessions = max;
    }

    void SessionStore::SetSessionRemovedCallback(SessionRemovedCallback callback)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_OnSessionRemoved = std::move(callback);
    }

    Session::Handle SessionStore::GenerateHandle()
    {
        return m_NextHandle.fetch_add(1);
    }

} // namespace nsdk::net
