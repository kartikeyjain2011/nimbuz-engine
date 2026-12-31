/*
 * NimbusStream SDK — Unix Domain Stream Socket Implementation
 * AMD ref: sdk/net/UnixStreamSocket.cpp (ssdk::net::UnixStreamSocket)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __linux__

#include "UnixStreamSocket.h"

#include <cstring>
#include <cerrno>
#include <unistd.h>

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    UnixStreamSocket::UnixStreamSocket()
        : Socket(AddressFamily::UNIX, SocketType::STREAM, SocketProtocol::UNIX)
    {
    }

    UnixStreamSocket::UnixStreamSocket(NativeHandle handle, const std::string& peerPath)
        : Socket(handle, nullptr, AddressFamily::UNIX, SocketType::STREAM, SocketProtocol::UNIX)
        , m_Path(peerPath)
    {
    }

    UnixStreamSocket::~UnixStreamSocket()
    {
        Close();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Address helper
    // ─────────────────────────────────────────────────────────────────────────

    sockaddr_un UnixStreamSocket::MakeSockAddr(const std::string& path)
    {
        sockaddr_un addr = {};
        addr.sun_family = AF_UNIX;

        if (!path.empty() && path[0] == ':')
        {
            // Abstract namespace: first byte is '\0', rest is the name
            addr.sun_path[0] = '\0';
            std::strncpy(addr.sun_path + 1, path.c_str() + 1,
                          sizeof(addr.sun_path) - 2);
        }
        else
        {
            std::strncpy(addr.sun_path, path.c_str(),
                          sizeof(addr.sun_path) - 1);
            addr.sun_path[sizeof(addr.sun_path) - 1] = '\0';
        }

        return addr;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Connect
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult UnixStreamSocket::Connect(const std::string& path)
    {
        // Open the socket if not already open
        if (m_Socket == INVALID_SOCKET)
        {
            SocketResult openResult = Open();
            if (openResult != SocketResult::OK)
            {
                return openResult;
            }
        }

        sockaddr_un addr = MakeSockAddr(path);
        socklen_t addrLen = sizeof(addr);

        // For abstract sockets, the length includes the leading '\0' + name
        if (!path.empty() && path[0] == ':')
        {
            addrLen = static_cast<socklen_t>(
                offsetof(sockaddr_un, sun_path) + 1 + path.length() - 1);
        }

        int rc = ::connect(m_Socket,
                           reinterpret_cast<const sockaddr*>(&addr),
                           addrLen);
        if (rc != 0)
        {
            return MapOSError(GetLastOSError());
        }

        m_Path = path;
        return SocketResult::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Listen
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult UnixStreamSocket::Listen(const std::string& path, int backlog)
    {
        if (m_Socket == INVALID_SOCKET)
        {
            SocketResult openResult = Open();
            if (openResult != SocketResult::OK)
            {
                return openResult;
            }
        }

        // Remove existing socket file (non-abstract paths only)
        if (!path.empty() && path[0] != ':')
        {
            ::unlink(path.c_str());
        }

        sockaddr_un addr = MakeSockAddr(path);
        socklen_t addrLen = sizeof(addr);

        if (!path.empty() && path[0] == ':')
        {
            addrLen = static_cast<socklen_t>(
                offsetof(sockaddr_un, sun_path) + 1 + path.length() - 1);
        }

        int rc = ::bind(m_Socket,
                        reinterpret_cast<const sockaddr*>(&addr),
                        addrLen);
        if (rc != 0)
        {
            return MapOSError(GetLastOSError());
        }

        rc = ::listen(m_Socket, backlog);
        if (rc != 0)
        {
            return MapOSError(GetLastOSError());
        }

        m_Path = path;
        return SocketResult::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Accept
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult UnixStreamSocket::Accept(UnixStreamSocket::Ptr& clientSocket)
    {
        sockaddr_un peerAddr = {};
        socklen_t peerLen = sizeof(peerAddr);

        NativeHandle clientHandle = ::accept(m_Socket,
                                             reinterpret_cast<sockaddr*>(&peerAddr),
                                             &peerLen);
        if (clientHandle == INVALID_SOCKET)
        {
            return MapOSError(GetLastOSError());
        }

        std::string peerPath;
        if (peerLen > offsetof(sockaddr_un, sun_path))
        {
            if (peerAddr.sun_path[0] == '\0')
            {
                // Abstract namespace
                peerPath = ":" + std::string(peerAddr.sun_path + 1,
                    peerLen - offsetof(sockaddr_un, sun_path) - 1);
            }
            else
            {
                peerPath = peerAddr.sun_path;
            }
        }

        clientSocket = std::make_shared<UnixStreamSocket>(clientHandle, peerPath);
        return SocketResult::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // SendAll / ReceiveAll
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult UnixStreamSocket::SendAll(const void* buf, size_t size)
    {
        const char* ptr = static_cast<const char*>(buf);
        size_t remaining = size;

        while (remaining > 0)
        {
            ssize_t sent = ::send(m_Socket, ptr, remaining, MSG_NOSIGNAL);
            if (sent < 0)
            {
                int err = errno;
                if (err == EINTR)
                {
                    continue;
                }
                return MapOSError(err);
            }
            if (sent == 0)
            {
                return SocketResult::CONNECTION_CLOSED;
            }
            ptr += sent;
            remaining -= static_cast<size_t>(sent);
        }

        return SocketResult::OK;
    }

    SocketResult UnixStreamSocket::ReceiveAll(void* buf, size_t size)
    {
        char* ptr = static_cast<char*>(buf);
        size_t remaining = size;

        while (remaining > 0)
        {
            ssize_t received = ::recv(m_Socket, ptr, remaining, 0);
            if (received < 0)
            {
                int err = errno;
                if (err == EINTR)
                {
                    continue;
                }
                return MapOSError(err);
            }
            if (received == 0)
            {
                return SocketResult::CONNECTION_CLOSED;
            }
            ptr += received;
            remaining -= static_cast<size_t>(received);
        }

        return SocketResult::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // File descriptor passing via SCM_RIGHTS
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult UnixStreamSocket::SendFd(int fd)
    {
        // We send a single dummy byte as the payload; the real data
        // is the file descriptor in the ancillary (control) message.
        char data = 'f';

        struct iovec iov = {};
        iov.iov_base = &data;
        iov.iov_len  = sizeof(data);

        // Allocate space for the control message
        char cmsBuf[CMSG_SPACE(sizeof(int))] = {};

        struct msghdr msg = {};
        msg.msg_iov        = &iov;
        msg.msg_iovlen     = 1;
        msg.msg_control    = cmsBuf;
        msg.msg_controllen = sizeof(cmsBuf);

        struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type  = SCM_RIGHTS;
        cmsg->cmsg_len   = CMSG_LEN(sizeof(int));
        *reinterpret_cast<int*>(CMSG_DATA(cmsg)) = fd;

        ssize_t rc = ::sendmsg(m_Socket, &msg, 0);
        if (rc != 1)
        {
            return SocketResult::UNKNOWN_ERROR;
        }

        return SocketResult::OK;
    }

    SocketResult UnixStreamSocket::RecvFd(int* fd)
    {
        char data = 0;

        struct iovec iov = {};
        iov.iov_base = &data;
        iov.iov_len  = sizeof(data);

        char cmsBuf[CMSG_SPACE(sizeof(int))] = {};

        struct msghdr msg = {};
        msg.msg_iov        = &iov;
        msg.msg_iovlen     = 1;
        msg.msg_control    = cmsBuf;
        msg.msg_controllen = sizeof(cmsBuf);

        ssize_t rc = ::recvmsg(m_Socket, &msg, 0);
        if (rc != 1)
        {
            return SocketResult::UNKNOWN_ERROR;
        }

        for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
             cmsg != nullptr;
             cmsg = CMSG_NXTHDR(&msg, cmsg))
        {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
            {
                *fd = *reinterpret_cast<int*>(CMSG_DATA(cmsg));
                return SocketResult::OK;
            }
        }

        return SocketResult::UNKNOWN_ERROR;
    }

} // namespace nsdk::net

#endif // __linux__
