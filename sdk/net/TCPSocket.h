/*
 * NimbusStream SDK — TCP Stream Socket
 * AMD ref: sdk/net/StreamSocket.h (ssdk::net::StreamSocket)
 * Namespace: nsdk::net
 *
 * TCP socket with listen/accept for server mode and stream read/write.
 * Extends Socket with TCP-specific operations.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Socket.h"

namespace nsdk::net
{
    class TCPSocket : public Socket
    {
    public:
        typedef std::shared_ptr<TCPSocket> Ptr;

        explicit TCPSocket(AddressFamily family = AddressFamily::IPv4);
        TCPSocket(NativeHandle handle, Address::Ptr peerAddr, AddressFamily family);
        ~TCPSocket() override;

        /// Start listening for incoming connections.
        SocketResult Listen(int backlog = SOMAXCONN);

        /// Accept an incoming connection. Blocks until a client connects.
        /// Returns a new TCPSocket for the accepted connection.
        SocketResult Accept(TCPSocket::Ptr& clientSocket);

        /// Send all data (loops until all bytes are sent or error).
        SocketResult SendAll(const void* buf, size_t size);

        /// Receive exactly `size` bytes (loops until all received or error).
        SocketResult ReceiveAll(void* buf, size_t size);

        /// Receive a line terminated by \r\n or \n.
        SocketResult ReceiveLine(std::string& line, size_t maxLen = 4096);

        /// Enable/disable TCP_NODELAY (Nagle's algorithm).
        SocketResult SetNoDelay(bool enable);

        /// Enable/disable SO_KEEPALIVE.
        SocketResult SetKeepAlive(bool enable);

        /// Enable/disable SO_REUSEADDR.
        SocketResult SetReuseAddr(bool enable);

        /// Shutdown one or both directions.
        SocketResult Shutdown(int how = 2); // 0=read, 1=write, 2=both
    };

    // Compatibility alias: AMD SDK uses net::StreamSocket, we use TCPSocket
    using StreamSocket = TCPSocket;

} // namespace nsdk::net
