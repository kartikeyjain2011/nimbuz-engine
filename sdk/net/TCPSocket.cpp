/*
 * NimbusStream SDK — TCP Stream Socket (Implementation)
 * AMD ref: sdk/net/StreamSocket.cpp (ssdk::net::StreamSocket)
 * Namespace: nsdk::net
 *
 * TCP socket with listen/accept, SendAll/ReceiveAll for reliable
 * stream delivery, and TCP_NODELAY for low-latency signaling.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TCPSocket.h"

#ifdef _WIN32
    #include <WS2tcpip.h>
#else
    #include <netinet/tcp.h>
#endif

#include <cstring>

namespace nsdk::net
{
    TCPSocket::TCPSocket(AddressFamily family)
        : Socket(family, SocketType::STREAM, SocketProtocol::TCP)
    {
    }

    TCPSocket::TCPSocket(NativeHandle handle, Address::Ptr peerAddr, AddressFamily family)
        : Socket(handle, std::move(peerAddr), family, SocketType::STREAM, SocketProtocol::TCP)
    {
    }

    TCPSocket::~TCPSocket() = default;

    SocketResult TCPSocket::Listen(int backlog)
    {
        if (m_Socket == INVALID_SOCKET) return SocketResult::SOCKET_NOT_OPEN;

        if (::listen(m_Socket, backlog) == -1)
        {
            return MapOSError(GetLastOSError());
        }
        return SocketResult::OK;
    }

    SocketResult TCPSocket::Accept(TCPSocket::Ptr& clientSocket)
    {
        if (m_Socket == INVALID_SOCKET) return SocketResult::SOCKET_NOT_OPEN;

        sockaddr_storage clientAddr = {};
        socklen_t addrLen = sizeof(clientAddr);

        NativeHandle clientHandle = ::accept(m_Socket,
            reinterpret_cast<sockaddr*>(&clientAddr), &addrLen);

        if (clientHandle == INVALID_SOCKET)
        {
            return MapOSError(GetLastOSError());
        }

        // Create appropriate address type based on address family
        Address::Ptr peerAddr;
        if (clientAddr.ss_family == AF_INET)
        {
            peerAddr = std::make_shared<IPv4Address>(
                reinterpret_cast<const sockaddr&>(clientAddr));
        }
        else
        {
            peerAddr = std::make_shared<Address>(
                reinterpret_cast<const sockaddr&>(clientAddr));
        }

        clientSocket = std::make_shared<TCPSocket>(clientHandle, peerAddr, m_AddrFamily);
        return SocketResult::OK;
    }

    SocketResult TCPSocket::SendAll(const void* buf, size_t size)
    {
        const uint8_t* ptr = static_cast<const uint8_t*>(buf);
        size_t remaining = size;

        while (remaining > 0)
        {
            size_t sent = 0;
            SocketResult result = Send(ptr, remaining, &sent);

            if (result != SocketResult::OK)
            {
                return result;
            }

            if (sent == 0)
            {
                return SocketResult::CONNECTION_TIMEOUT;
            }

            ptr += sent;
            remaining -= sent;
        }

        return SocketResult::OK;
    }

    SocketResult TCPSocket::ReceiveAll(void* buf, size_t size)
    {
        uint8_t* ptr = static_cast<uint8_t*>(buf);
        size_t remaining = size;

        while (remaining > 0)
        {
            size_t received = 0;
            SocketResult result = Receive(ptr, remaining, &received);

            if (result != SocketResult::OK)
            {
                return result;
            }

            if (received == 0)
            {
                return SocketResult::CONNECTION_TIMEOUT;
            }

            ptr += received;
            remaining -= received;
        }

        return SocketResult::OK;
    }

    SocketResult TCPSocket::ReceiveLine(std::string& line, size_t maxLen)
    {
        line.clear();
        line.reserve(256);

        char ch = 0;
        while (line.size() < maxLen)
        {
            size_t received = 0;
            SocketResult result = Receive(&ch, 1, &received);

            if (result != SocketResult::OK)
            {
                return result;
            }

            if (ch == '\n')
            {
                // Strip trailing \r if present
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                return SocketResult::OK;
            }

            line.push_back(ch);
        }

        return SocketResult::OK;
    }

    SocketResult TCPSocket::SetNoDelay(bool enable)
    {
        int flag = enable ? 1 : 0;
        return SetSocketOpt(IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));
    }

    SocketResult TCPSocket::SetKeepAlive(bool enable)
    {
        int flag = enable ? 1 : 0;
        return SetSocketOpt(SOL_SOCKET, SO_KEEPALIVE, &flag, sizeof(flag));
    }

    SocketResult TCPSocket::SetReuseAddr(bool enable)
    {
        int flag = enable ? 1 : 0;
        return SetSocketOpt(SOL_SOCKET, SO_REUSEADDR, &flag, sizeof(flag));
    }

    SocketResult TCPSocket::Shutdown(int how)
    {
        if (m_Socket == INVALID_SOCKET) return SocketResult::SOCKET_NOT_OPEN;

#ifdef _WIN32
        int sdHow = (how == 0) ? SD_RECEIVE : (how == 1) ? SD_SEND : SD_BOTH;
#else
        int sdHow = (how == 0) ? SHUT_RD : (how == 1) ? SHUT_WR : SHUT_RDWR;
#endif

        if (::shutdown(m_Socket, sdHow) == -1)
        {
            return MapOSError(GetLastOSError());
        }
        return SocketResult::OK;
    }

} // namespace nsdk::net
