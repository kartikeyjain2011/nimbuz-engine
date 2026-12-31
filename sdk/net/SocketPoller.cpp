/*
 * NimbusStream SDK — Socket Poller (Implementation)
 * AMD ref: sdk/net/Selector.cpp (ssdk::net::Selector)
 * Namespace: nsdk::net
 *
 * select()-based socket multiplexer. Watches sets of sockets for
 * read/write readiness with configurable timeout.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "SocketPoller.h"

#include <algorithm>

namespace nsdk::net
{
    SocketPoller::SocketPoller() = default;
    SocketPoller::~SocketPoller() = default;

    SocketPoller::PollResult SocketPoller::AddReadable(Socket* socket)
    {
        if (socket == nullptr) return PollResult::INVALID_ARG;

        // Check if already tracked (compare raw pointers)
        for (const auto& existing : m_ReadableSockets)
        {
            if (existing.get() == socket) return PollResult::OK;
        }

        // Non-owning shared_ptr — socket lifetime managed by caller
        auto ptr = std::shared_ptr<Socket>(socket, [](Socket*) {});
        m_ReadableSockets.insert(ptr);
        return PollResult::OK;
    }

    SocketPoller::PollResult SocketPoller::AddWritable(Socket* socket)
    {
        if (socket == nullptr) return PollResult::INVALID_ARG;

        for (const auto& existing : m_WritableSockets)
        {
            if (existing.get() == socket) return PollResult::OK;
        }

        auto ptr = std::shared_ptr<Socket>(socket, [](Socket*) {});
        m_WritableSockets.insert(ptr);
        return PollResult::OK;
    }

    void SocketPoller::Remove(Socket* socket)
    {
        if (socket == nullptr) return;

        for (auto it = m_ReadableSockets.begin(); it != m_ReadableSockets.end(); )
        {
            if (it->get() == socket) it = m_ReadableSockets.erase(it);
            else ++it;
        }
        for (auto it = m_WritableSockets.begin(); it != m_WritableSockets.end(); )
        {
            if (it->get() == socket) it = m_WritableSockets.erase(it);
            else ++it;
        }
    }

    void SocketPoller::Clear()
    {
        m_ReadableSockets.clear();
        m_WritableSockets.clear();
    }

    SocketPoller::PollResult SocketPoller::WaitToRead(int32_t timeoutMs, Socket::Set& readable)
    {
        readable.clear();

        if (m_ReadableSockets.empty())
        {
            return PollResult::EMPTY_SET;
        }

        fd_set readFds;
        Socket::NativeHandle maxFd = 0;
        FD_ZERO(&readFds);
        SocketSetToFDSet(m_ReadableSockets, &readFds, maxFd);

        struct timeval tv = {};
        struct timeval* pTv = nullptr;
        if (timeoutMs >= 0)
        {
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            pTv = &tv;
        }

        int result = ::select(static_cast<int>(maxFd) + 1, &readFds, nullptr, nullptr, pTv);

        if (result == -1) return PollResult::SELECT_FAILED;
        if (result == 0)  return PollResult::TIMEOUT;

        if (FindReadySockets(m_ReadableSockets, &readFds, readable) == 0)
        {
            return PollResult::EMPTY_SET;
        }

        return PollResult::OK;
    }

    SocketPoller::PollResult SocketPoller::WaitToWrite(int32_t timeoutMs, Socket::Set& writable)
    {
        writable.clear();

        if (m_WritableSockets.empty())
        {
            return PollResult::EMPTY_SET;
        }

        fd_set writeFds;
        Socket::NativeHandle maxFd = 0;
        FD_ZERO(&writeFds);
        SocketSetToFDSet(m_WritableSockets, &writeFds, maxFd);

        struct timeval tv = {};
        struct timeval* pTv = nullptr;
        if (timeoutMs >= 0)
        {
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            pTv = &tv;
        }

        int result = ::select(static_cast<int>(maxFd) + 1, nullptr, &writeFds, nullptr, pTv);

        if (result == -1) return PollResult::SELECT_FAILED;
        if (result == 0)  return PollResult::TIMEOUT;

        if (FindReadySockets(m_WritableSockets, &writeFds, writable) == 0)
        {
            return PollResult::EMPTY_SET;
        }

        return PollResult::OK;
    }

    SocketPoller::PollResult SocketPoller::WaitToReadAndWrite(
        int32_t timeoutMs, Socket::Set& readable, Socket::Set& writable)
    {
        readable.clear();
        writable.clear();

        if (m_ReadableSockets.empty() && m_WritableSockets.empty())
        {
            return PollResult::EMPTY_SET;
        }

        fd_set readFds, writeFds;
        Socket::NativeHandle maxFd = 0;

        FD_ZERO(&readFds);
        FD_ZERO(&writeFds);

        SocketSetToFDSet(m_ReadableSockets, &readFds, maxFd);
        SocketSetToFDSet(m_WritableSockets, &writeFds, maxFd);

        struct timeval tv = {};
        struct timeval* pTv = nullptr;

        if (timeoutMs >= 0)
        {
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            pTv = &tv;
        }
        // timeoutMs < 0 → pTv stays nullptr → infinite wait

        int result = ::select(
            static_cast<int>(maxFd) + 1,
            m_ReadableSockets.empty() ? nullptr : &readFds,
            m_WritableSockets.empty() ? nullptr : &writeFds,
            nullptr,    // no exceptfds
            pTv);

        if (result == -1)
        {
            return PollResult::SELECT_FAILED;
        }

        if (result == 0)
        {
            return PollResult::TIMEOUT;
        }

        FindReadySockets(m_ReadableSockets, &readFds, readable);
        FindReadySockets(m_WritableSockets, &writeFds, writable);

        return PollResult::OK;
    }

    void SocketPoller::SocketSetToFDSet(const Socket::Set& in, fd_set* out,
                                         Socket::NativeHandle& maxFd) const
    {
        for (const auto& sock : in)
        {
            if (sock == nullptr) continue;
            Socket::NativeHandle fd = sock->GetNativeHandle();
            if (fd == INVALID_SOCKET) continue;

            FD_SET(fd, out);
            if (fd > maxFd) maxFd = fd;
        }
    }

    size_t SocketPoller::FindReadySockets(const Socket::Set& in, const fd_set* native,
                                           Socket::Set& ready) const
    {
        size_t count = 0;
        for (const auto& sock : in)
        {
            if (sock == nullptr) continue;
            Socket::NativeHandle fd = sock->GetNativeHandle();
            if (fd == INVALID_SOCKET) continue;

            if (FD_ISSET(fd, native))
            {
                ready.insert(sock);
                ++count;
            }
        }
        return count;
    }

} // namespace nsdk::net
