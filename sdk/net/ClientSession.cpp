/*
 * NimbusStream SDK — Abstract Client Session Implementation
 * AMD ref: sdk/net/ClientSession.cpp (ssdk::net::ClientSession)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ClientSession.h"
#include "SocketPoller.h"

#include <chrono>

namespace nsdk::net
{
    static constexpr int SELECTOR_FLUSH_INTERVAL_MS = 120;

    // ─────────────────────────────────────────────────────────────────────────
    // Construction
    // ─────────────────────────────────────────────────────────────────────────

    ClientSession::ClientSession(Socket* socket, const Address& peer, size_t receiveBufSize)
        : m_Socket(socket, [](Socket*){})   // non-owning shared_ptr when constructed from raw
        , m_Peer(peer)
        , m_ReceiveBufSize(receiveBufSize)
        , m_TxMaxFragmentSize(receiveBufSize)
        , m_LastActivityTime(Clock::now())
    {
        // If the socket is already managed by a shared_ptr elsewhere, the caller
        // should pass a properly ref-counted pointer. This constructor wraps a
        // raw pointer with a no-op deleter for compatibility with the AMD pattern
        // where Socket* is passed from the Client/Server owner.
        m_ReceiveBuf = std::make_unique<char[]>(m_ReceiveBufSize);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Lifecycle
    // ─────────────────────────────────────────────────────────────────────────

    void ClientSession::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Socket)
        {
            m_Socket->Close();
        }
        m_Terminated.store(true);
    }

    void ClientSession::Touch()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_LastActivityTime = Clock::now();
    }

    double ClientSession::GetElapsedTimeSinceLastActivity() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto now = Clock::now();
        return std::chrono::duration<double>(now - m_LastActivityTime).count();
    }

    void ClientSession::SetTimeout(int timeoutSec)
    {
        m_Timeout = timeoutSec;
    }

    void ClientSession::SetReceiveBufferSize(size_t size)
    {
        m_ReceiveBufSize = size;
        m_ReceiveBuf = std::make_unique<char[]>(m_ReceiveBufSize);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // WaitForIncoming — selector-based receive loop
    // ─────────────────────────────────────────────────────────────────────────

    ClientSession::Result ClientSession::WaitForIncoming()
    {
        Result result = Result::OK;

        SocketPoller poller;
        poller.AddReadable(m_Socket.get());

        Socket::Set readableSockets;

        do
        {
            // Check termination before blocking
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                if (m_Terminated.load())
                {
                    return Result::CONNECTION_TERMINATED;
                }
            }

            auto pollResult = poller.WaitToRead(SELECTOR_FLUSH_INTERVAL_MS, readableSockets);

            // Check termination after blocking
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                if (m_Terminated.load())
                {
                    return Result::CONNECTION_TERMINATED;
                }
            }

            switch (pollResult)
            {
            case SocketPoller::PollResult::OK:
                result = ProcessIncomingMessages();
                if (result != Result::OK)
                {
                    OnSessionTimeout();
                    result = Result::RECEIVE_FAILED;
                }
                break;

            case SocketPoller::PollResult::TIMEOUT:
                if (GetElapsedTimeSinceLastActivity() >= static_cast<double>(m_Timeout))
                {
                    OnSessionTimeout();
                    result = Result::TIMEOUT;
                }
                else
                {
                    // Give subclass a chance to process queued work
                    if (OnTickNotify())
                    {
                        result = Result::OK;
                    }
                    else
                    {
                        result = Result::TICK;
                    }
                }
                break;

            default:
                OnSessionTimeout();
                result = Result::RECEIVE_FAILED;
                break;
            }
        } while (result == Result::TICK);

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send — selector-based write with timeout
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult ClientSession::Send(const void* buf, size_t size, size_t* bytesSent, int flags)
    {
        SocketPoller poller;
        poller.AddWritable(m_Socket.get());

        Socket::Set readyToSend;
        int timeoutMs = m_Timeout * 1000;

        bool retry = false;
        SocketResult result = SocketResult::UNKNOWN_ERROR;

        do
        {
            retry = false;
            auto pollResult = poller.WaitToWrite(timeoutMs, readyToSend);

            switch (pollResult)
            {
            case SocketPoller::PollResult::OK:
                if (!readyToSend.empty())
                {
                    result = m_Socket->Send(buf, size, bytesSent, flags);
                }
                else
                {
                    retry = true;
                }
                break;

            case SocketPoller::PollResult::TIMEOUT:
                result = SocketResult::CONNECTION_TIMEOUT;
                break;

            default:
                result = SocketResult::UNKNOWN_ERROR;
                break;
            }
        } while (retry);

        return result;
    }

} // namespace nsdk::net
