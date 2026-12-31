/*
 * NimbusStream SDK — Unix Domain Stream Socket
 * AMD ref: sdk/net/UnixStreamSocket.h (ssdk::net::UnixStreamSocket)
 * Namespace: nsdk::net
 *
 * AF_UNIX stream socket for local IPC on Linux. Supports connect
 * to a filesystem path (or abstract namespace), listen/accept,
 * and file descriptor passing via SCM_RIGHTS.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "TCPSocket.h"

#ifdef __linux__

#include <sys/un.h>
#include <string>

namespace nsdk::net
{
    class UnixStreamSocket : public Socket
    {
    public:
        typedef std::shared_ptr<UnixStreamSocket> Ptr;

        /// Create an unconnected Unix domain stream socket.
        UnixStreamSocket();

        virtual ~UnixStreamSocket();

        /// Connect to a Unix domain socket at the given path.
        /// Paths starting with ':' use the Linux abstract namespace.
        using Socket::Connect;  // bring parent overloads into scope
        SocketResult Connect(const std::string& path);

        /// Bind to a Unix domain socket path and start listening.
        SocketResult Listen(const std::string& path, int backlog = SOMAXCONN);

        /// Accept an incoming connection. Returns a new UnixStreamSocket.
        SocketResult Accept(UnixStreamSocket::Ptr& clientSocket);

        /// Send all data (loops until all bytes are sent or error).
        SocketResult SendAll(const void* buf, size_t size);

        /// Receive exactly `size` bytes (loops until all received or error).
        SocketResult ReceiveAll(void* buf, size_t size);

        /// Send a file descriptor over the socket via SCM_RIGHTS.
        SocketResult SendFd(int fd);

        /// Receive a file descriptor from the socket via SCM_RIGHTS.
        SocketResult RecvFd(int* fd);

        /// Get the path this socket is bound/connected to.
        const std::string& GetPath() const { return m_Path; }

    public:
        /// Internal constructor for accepted connections.
        UnixStreamSocket(NativeHandle handle, const std::string& peerPath);

    private:
        /// Build a sockaddr_un from a path string.
        /// Handles abstract namespace (leading ':' → leading '\0').
        static sockaddr_un MakeSockAddr(const std::string& path);

        std::string m_Path;
    };

} // namespace nsdk::net

#endif // __linux__
