/*
 * NimbusStream SDK — UDP Datagram Server Implementation
 * AMD ref: sdk/net/DatagramServer.cpp (ssdk::net::DatagramServer)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "DatagramServer.h"
#include "SocketAddress.h"

#include <algorithm>

namespace nsdk::net
{
    static constexpr int SELECTOR_FLUSH_INTERVAL_MS = 120;

    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    DatagramServer::DatagramServer(UDPSocket* socket, size_t maxDatagramSize,
                                   size_t maxConnections, int disconnectTimeoutSec)
        : m_Socket(socket, [](UDPSocket*){})  // non-owning
        , m_ReceiveBufferSize(maxDatagramSize)
        , m_MaxConnections(maxConnections)
        , m_DisconnectTimeout(disconnectTimeoutSec)
    {
    }

    DatagramServer::~DatagramServer()
    {
        Shutdown();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Start / Shutdown
    // ─────────────────────────────────────────────────────────────────────────

    DatagramServer::Result DatagramServer::Start()
    {
        if (m_Running.load())
        {
            return Result::OK;
        }

        m_Terminate.store(false);
        m_Running.store(true);

        m_AcceptThread = std::thread([this]()
        {
            AcceptConnections();
            m_Running.store(false);
        });

        return Result::OK;
    }

    DatagramServer::Result DatagramServer::Shutdown()
    {
        m_Terminate.store(true);

        if (m_AcceptThread.joinable())
        {
            m_AcceptThread.join();
        }

        // Terminate all sessions
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            for (auto& session : m_Sessions)
            {
                session->Terminate();
            }
            m_Sessions.clear();
        }

        m_Running.store(false);
        return Result::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Session management
    // ─────────────────────────────────────────────────────────────────────────

    size_t DatagramServer::GetSessionCount() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Sessions.size();
    }

    DatagramServerSession::Ptr DatagramServer::FindSession(const Address& peer) const
    {
        for (const auto& session : m_Sessions)
        {
            if (session->GetPeerAddress() == peer)
            {
                return session;
            }
        }
        return nullptr;
    }

    DatagramServer::Result DatagramServer::RegisterSession(DatagramServerSession::Ptr session)
    {
        if (!session)
        {
            return Result::SESSION_CREATE_FAILED;
        }
        m_Sessions.push_back(std::move(session));
        return Result::OK;
    }

    void DatagramServer::CleanupTimedOutSessions()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Sessions.erase(
            std::remove_if(m_Sessions.begin(), m_Sessions.end(),
                [this](const DatagramServerSession::Ptr& session)
                {
                    if (session->IsTerminated())
                    {
                        return true;
                    }
                    if (session->GetIdleSeconds() >= static_cast<double>(m_DisconnectTimeout))
                    {
                        session->Terminate();
                        return true;
                    }
                    return false;
                }),
            m_Sessions.end());
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Selector timeout — tick all sessions
    // ─────────────────────────────────────────────────────────────────────────

    void DatagramServer::OnSelectorTimeout()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (auto& session : m_Sessions)
        {
            if (session->GetIdleSeconds() < static_cast<double>(m_DisconnectTimeout))
            {
                session->OnTickNotify();
            }
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Process a single incoming datagram
    // ─────────────────────────────────────────────────────────────────────────

    DatagramServer::Result DatagramServer::ProcessIncomingDatagram(uint8_t* buf)
    {
        size_t bytesReceived = 0;
        Address::Ptr senderAddr;

        SocketResult sockResult = m_Socket->ReceiveFrom(
            buf, m_ReceiveBufferSize, &bytesReceived, senderAddr);

        if (m_Terminate.load())
        {
            return Result::SERVER_SHUTDOWN;
        }

        if (sockResult != SocketResult::OK || bytesReceived == 0)
        {
            if (sockResult == SocketResult::CONNECTION_RESET ||
                sockResult == SocketResult::CONNECTION_ABORTED)
            {
                return Result::CLIENT_DISCONNECTED;
            }
            return Result::RECEIVE_FAILED;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Try to find an existing session for this sender
        Address sender;
        if (senderAddr)
        {
            sender = *senderAddr;
        }

        DatagramServerSession::Ptr session = FindSession(sender);

        if (!session)
        {
            // No existing session — create a new one
            if (m_Sessions.size() >= m_MaxConnections)
            {
                return Result::MAX_CONNECTIONS_REACHED;
            }

            session = OnCreateSession(sender, m_Socket.get(), buf, bytesReceived);
            if (!session)
            {
                return Result::SESSION_CREATE_FAILED;
            }

            session->Touch();
            Result regResult = RegisterSession(session);
            if (regResult != Result::OK)
            {
                return regResult;
            }
        }

        // Route the datagram to the session
        session->Touch();
        session->OnDataReceived(buf, bytesReceived, sender);

        return Result::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Main receive loop
    // ─────────────────────────────────────────────────────────────────────────

    DatagramServer::Result DatagramServer::AcceptConnections()
    {
        auto readBuf = std::make_unique<uint8_t[]>(m_ReceiveBufferSize);

        SocketPoller poller;
        poller.AddReadable(m_Socket.get());

        Socket::Set readableSockets;
        Result result = Result::OK;

        while (!m_Terminate.load())
        {
            auto pollResult = poller.WaitToRead(SELECTOR_FLUSH_INTERVAL_MS, readableSockets);

            if (m_Terminate.load())
            {
                break;
            }

            switch (pollResult)
            {
            case SocketPoller::PollResult::OK:
                if (!readableSockets.empty())
                {
                    result = ProcessIncomingDatagram(readBuf.get());
                    if (result == Result::SERVER_SHUTDOWN)
                    {
                        return result;
                    }
                    // CLIENT_DISCONNECTED and SESSION_CREATE_FAILED are non-fatal
                }
                break;

            case SocketPoller::PollResult::TIMEOUT:
                OnSelectorTimeout();
                break;

            default:
                break;
            }

            CleanupTimedOutSessions();
        }

        return Result::SERVER_SHUTDOWN;
    }

} // namespace nsdk::net
