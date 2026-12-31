/*
 * NimbusStream SDK — Connection Manager (Implementation)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ConnectionManager.h"

namespace nsdk::net
{
    ConnectionManager::ConnectionManager()
        : ConnectionManager(Config{})
    {
    }

    ConnectionManager::ConnectionManager(const Config& config)
        : m_Config(config)
        , m_Store(std::make_shared<SessionStore>(config.maxConnections))
    {
        m_Store->SetSessionRemovedCallback([this](Session::Handle handle) {
            if (m_OnDisconnected)
            {
                m_OnDisconnected(handle);
            }
        });
    }

    ConnectionManager::~ConnectionManager()
    {
        Stop();
    }

    void ConnectionManager::Start()
    {
        if (m_Running.load()) return;

        m_Running.store(true);
        m_CleanupThread = std::thread(&ConnectionManager::CleanupLoop, this);
    }

    void ConnectionManager::Stop()
    {
        m_Running.store(false);

        if (m_CleanupThread.joinable())
        {
            m_CleanupThread.join();
        }

        DisconnectAll();
    }

    Session::Handle ConnectionManager::AcceptConnection(const std::string& clientAddress)
    {
        if (IsAtCapacity())
        {
            return Session::INVALID_HANDLE;
        }

        Session::Handle handle = m_Store->CreateSession();
        if (handle == Session::INVALID_HANDLE)
        {
            return Session::INVALID_HANDLE;
        }

        auto session = m_Store->GetSession(handle);
        if (session)
        {
            session->SetClientAddress(clientAddress);
            session->SetState(Session::State::CONNECTED);
        }

        ConnectionCallback cb;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            cb = m_OnConnected;
        }
        if (cb)
        {
            cb(handle);
        }

        return handle;
    }

    bool ConnectionManager::Disconnect(Session::Handle handle)
    {
        auto session = m_Store->GetSession(handle);
        if (session)
        {
            session->SetState(Session::State::DISCONNECTING);
        }
        return m_Store->RemoveSession(handle);
    }

    void ConnectionManager::DisconnectAll()
    {
        auto sessions = m_Store->GetActiveSessions();
        for (auto handle : sessions)
        {
            Disconnect(handle);
        }
    }

    uint32_t ConnectionManager::GetActiveConnectionCount() const
    {
        return m_Store->GetSessionCount();
    }

    bool ConnectionManager::IsAtCapacity() const
    {
        return m_Store->GetSessionCount() >= m_Config.maxConnections;
    }

    void ConnectionManager::SetOnConnected(ConnectionCallback cb)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_OnConnected = std::move(cb);
    }

    void ConnectionManager::SetOnDisconnected(ConnectionCallback cb)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_OnDisconnected = std::move(cb);
    }

    void ConnectionManager::CleanupLoop()
    {
        while (m_Running.load())
        {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(
                    static_cast<int64_t>(m_Config.cleanupIntervalSec * 1000)));

            if (!m_Running.load()) break;

            m_Store->CleanupExpiredSessions(m_Config.idleTimeoutSec);
        }
    }

} // namespace nsdk::net
