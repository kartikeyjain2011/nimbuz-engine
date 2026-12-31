/*
 * NimbusStream SDK — Socket Poller (select/epoll multiplexer)
 * AMD ref: sdk/net/Selector.h (ssdk::net::Selector)
 * Namespace: nsdk::net
 *
 * Multiplexes multiple sockets for read/write readiness.
 * Uses select() for portability (Windows + Linux).
 * Could be extended to epoll (Linux) or IOCP (Windows) for scale.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Socket.h"

#include <memory>
#include <vector>
#include <chrono>

#ifndef _WIN32
    #include <sys/select.h>
#endif

namespace nsdk::net
{
    class SocketPoller
    {
    public:
        typedef std::shared_ptr<SocketPoller> Ptr;

        enum class PollResult
        {
            OK,
            TIMEOUT,
            INVALID_ARG,
            SELECT_FAILED,
            EMPTY_SET
        };

        SocketPoller();
        ~SocketPoller();

        // Prevent copy
        SocketPoller(const SocketPoller&) = delete;
        SocketPoller& operator=(const SocketPoller&) = delete;

        /// Add a socket to the readable watch set.
        PollResult AddReadable(Socket* socket);

        /// Add a socket to the writable watch set.
        PollResult AddWritable(Socket* socket);

        /// Remove a socket from all watch sets.
        void Remove(Socket* socket);

        /// Clear all watch sets.
        void Clear();

        /// Wait for readable sockets. Returns ready sockets in `readable`.
        /// @param timeoutMs  Timeout in milliseconds (0 = non-blocking, -1 = infinite)
        PollResult WaitToRead(int32_t timeoutMs, Socket::Set& readable);

        /// Wait for writable sockets. Returns ready sockets in `writable`.
        PollResult WaitToWrite(int32_t timeoutMs, Socket::Set& writable);

        /// Wait for both readable and writable sockets.
        PollResult WaitToReadAndWrite(int32_t timeoutMs, Socket::Set& readable, Socket::Set& writable);

    private:
        void SocketSetToFDSet(const Socket::Set& in, fd_set* out, Socket::NativeHandle& maxFd) const;
        size_t FindReadySockets(const Socket::Set& in, const fd_set* native, Socket::Set& ready) const;

        Socket::Set m_ReadableSockets;
        Socket::Set m_WritableSockets;
    };

    // Compatibility alias: AMD SDK uses net::Selector, we use SocketPoller
    // This wrapper provides the AMD-style API on top of SocketPoller
    class Selector
    {
    public:
        typedef SocketPoller::PollResult Result;

        void AddWritableSocket(Socket* socket) { m_Poller.AddWritable(socket); }
        void AddReadableSocket(Socket* socket) { m_Poller.AddReadable(socket); }

        Result WaitToWrite(struct timeval timeout, Socket::Set& ready)
        {
            int32_t timeoutMs = static_cast<int32_t>(timeout.tv_sec * 1000 + timeout.tv_usec / 1000);
            return m_Poller.WaitToWrite(timeoutMs, ready);
        }

        Result WaitToRead(struct timeval timeout, Socket::Set& ready)
        {
            int32_t timeoutMs = static_cast<int32_t>(timeout.tv_sec * 1000 + timeout.tv_usec / 1000);
            return m_Poller.WaitToRead(timeoutMs, ready);
        }

    private:
        SocketPoller m_Poller;
    };

} // namespace nsdk::net
