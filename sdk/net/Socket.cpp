/*
 * NimbusStream SDK — Socket Base Class (Implementation)
 * AMD ref: sdk/net/Socket.cpp (ssdk::net::Socket)
 * Namespace: nsdk::net
 *
 * Cross-platform BSD/Winsock2 socket wrapper with error mapping,
 * timeout support, and address resolution.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Socket.h"

#ifdef _WIN32
    #include <WS2tcpip.h>
#else
    #include <sys/select.h>
    #include <fcntl.h>
    #include <net/if.h>
    #include <ifaddrs.h>
#endif

#include <cstring>

namespace nsdk::net
{
    // ═════════════════════════════════════════════════════════════════════════
    // Address
    // ═════════════════════════════════════════════════════════════════════════

    Address::Address()
    {
        std::memset(&m_SockAddr, 0, sizeof(m_SockAddr));
    }

    Address::Address(const Address& other)
    {
        std::memcpy(&m_SockAddr, &other.m_SockAddr, sizeof(m_SockAddr));
    }

    Address::Address(const sockaddr& other)
    {
        std::memset(&m_SockAddr, 0, sizeof(m_SockAddr));
        std::memcpy(&m_SockAddr, &other, sizeof(sockaddr));
    }

    Address& Address::operator=(const Address& other)
    {
        if (this != &other)
        {
            std::memcpy(&m_SockAddr, &other.m_SockAddr, sizeof(m_SockAddr));
        }
        return *this;
    }

    bool Address::operator==(const Address& other) const
    {
        return std::memcmp(&m_SockAddr, &other.m_SockAddr, sizeof(m_SockAddr)) == 0;
    }

    bool Address::operator<(const Address& other) const
    {
        return std::memcmp(&m_SockAddr, &other.m_SockAddr, sizeof(m_SockAddr)) < 0;
    }

    AddressFamily Address::GetAddressFamily() const
    {
        return static_cast<AddressFamily>(m_SockAddr.ss_family);
    }

    const sockaddr& Address::ToSockAddr() const
    {
        return reinterpret_cast<const sockaddr&>(m_SockAddr);
    }

    sockaddr& Address::ToSockAddr()
    {
        return reinterpret_cast<sockaddr&>(m_SockAddr);
    }

    size_t Address::GetSize() const
    {
        switch (static_cast<AddressFamily>(m_SockAddr.ss_family))
        {
        case AddressFamily::IPv4: return sizeof(sockaddr_in);
        case AddressFamily::IPv6: return sizeof(sockaddr_in6);
#ifdef __linux__
        case AddressFamily::UNIX: return sizeof(sockaddr_un);
#endif
        default: return sizeof(sockaddr_storage);
        }
    }

    std::string Address::GetAddressAsString() const
    {
        return "(unknown)";
    }

    Address::Ptr Address::Duplicate() const
    {
        return std::make_shared<Address>(*this);
    }

    // ═════════════════════════════════════════════════════════════════════════
    // IPv4Address
    // ═════════════════════════════════════════════════════════════════════════

    IPv4Address::IPv4Address()
    {
        auto& sin = reinterpret_cast<sockaddr_in&>(m_SockAddr);
        sin.sin_family = AF_INET;
        sin.sin_addr.s_addr = INADDR_ANY;
        sin.sin_port = 0;
    }

    IPv4Address::IPv4Address(const std::string& host, uint16_t port)
    {
        auto& sin = reinterpret_cast<sockaddr_in&>(m_SockAddr);
        sin.sin_family = AF_INET;
        sin.sin_port = htons(port);

        if (host.empty() || host == "*" || host == "0.0.0.0")
        {
            sin.sin_addr.s_addr = INADDR_ANY;
        }
        else
        {
            inet_pton(AF_INET, host.c_str(), &sin.sin_addr);
        }
    }

    IPv4Address::IPv4Address(const sockaddr& other) : Address(other) {}
    IPv4Address::IPv4Address(const sockaddr_in& other)
    {
        std::memcpy(&m_SockAddr, &other, sizeof(sockaddr_in));
    }
    IPv4Address::IPv4Address(const Address& other) : Address(other) {}

    uint16_t IPv4Address::GetPort() const
    {
        return ntohs(reinterpret_cast<const sockaddr_in&>(m_SockAddr).sin_port);
    }

    void IPv4Address::SetPort(uint16_t port)
    {
        reinterpret_cast<sockaddr_in&>(m_SockAddr).sin_port = htons(port);
    }

    in_addr IPv4Address::GetAddress() const
    {
        return reinterpret_cast<const sockaddr_in&>(m_SockAddr).sin_addr;
    }

    void IPv4Address::SetAddress(const std::string& addr)
    {
        if (addr.empty() || addr == "0.0.0.0")
        {
            reinterpret_cast<sockaddr_in&>(m_SockAddr).sin_addr.s_addr = INADDR_ANY;
        }
        else
        {
            inet_pton(AF_INET, addr.c_str(), &reinterpret_cast<sockaddr_in&>(m_SockAddr).sin_addr);
        }
    }

    void IPv4Address::SetAddress(const in_addr& addr)
    {
        reinterpret_cast<sockaddr_in&>(m_SockAddr).sin_addr = addr;
    }

    std::string IPv4Address::GetAddressAsString() const
    {
        char buf[INET_ADDRSTRLEN] = {};
        const auto& sin = reinterpret_cast<const sockaddr_in&>(m_SockAddr);
        inet_ntop(AF_INET, &sin.sin_addr, buf, sizeof(buf));
        return std::string(buf) + ":" + std::to_string(ntohs(sin.sin_port));
    }

    Address::Ptr IPv4Address::Duplicate() const
    {
        return std::make_shared<IPv4Address>(*this);
    }

    const sockaddr_in& IPv4Address::ToSockAddr_In() const
    {
        return reinterpret_cast<const sockaddr_in&>(m_SockAddr);
    }

    sockaddr_in& IPv4Address::ToSockAddr_In()
    {
        return reinterpret_cast<sockaddr_in&>(m_SockAddr);
    }

#ifdef __linux__
    std::string IPv4Address::GetInterfaceName() const
    {
        struct ifaddrs* ifAddrList = nullptr;
        std::string result;

        if (getifaddrs(&ifAddrList) == 0)
        {
            for (auto* ifa = ifAddrList; ifa != nullptr; ifa = ifa->ifa_next)
            {
                if (ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != AF_INET)
                    continue;

                auto* ifAddr = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
                if (ifAddr->sin_addr.s_addr == GetAddress().s_addr)
                {
                    result = ifa->ifa_name;
                    break;
                }
            }
            freeifaddrs(ifAddrList);
        }
        return result;
    }
#endif

    // ═════════════════════════════════════════════════════════════════════════
    // Socket
    // ═════════════════════════════════════════════════════════════════════════

    Socket::Socket(AddressFamily family, SocketType type, SocketProtocol protocol)
        : m_AddrFamily(family)
        , m_SocketType(type)
        , m_Protocol(protocol)
    {
        Open();
    }

    Socket::Socket(NativeHandle handle, Address::Ptr peerAddr,
                   AddressFamily family, SocketType type, SocketProtocol protocol)
        : m_Socket(handle)
        , m_AddrFamily(family)
        , m_SocketType(type)
        , m_Protocol(protocol)
        , m_PeerAddress(std::move(peerAddr))
    {
    }

    Socket::~Socket()
    {
        Close();
    }

    bool Socket::operator==(const Socket& other) const
    {
        return m_Socket == other.m_Socket &&
               m_AddrFamily == other.m_AddrFamily &&
               m_SocketType == other.m_SocketType &&
               m_Protocol == other.m_Protocol;
    }

    SocketResult Socket::Open()
    {
        if (m_Socket != INVALID_SOCKET)
        {
            return SocketResult::SOCKET_ALREADY_OPEN;
        }

        m_Socket = ::socket(
            static_cast<int>(m_AddrFamily),
            static_cast<int>(m_SocketType),
            static_cast<int>(m_Protocol));

        if (m_Socket == INVALID_SOCKET)
        {
            return MapOSError(GetLastOSError());
        }

        return SocketResult::OK;
    }

    SocketResult Socket::Close()
    {
        if (m_Socket == INVALID_SOCKET)
        {
            return SocketResult::SOCKET_NOT_OPEN;
        }

#ifdef _WIN32
        ::closesocket(m_Socket);
#else
        ::close(m_Socket);
#endif
        m_Socket = INVALID_SOCKET;
        m_PeerAddress = nullptr;
        return SocketResult::OK;
    }

    SocketResult Socket::Bind(const Address& address)
    {
        if (m_Socket == INVALID_SOCKET)
        {
            return SocketResult::SOCKET_NOT_OPEN;
        }

#ifdef __linux__
        // On Linux, binding by IP breaks broadcast. Bind to interface name instead.
        if (address.GetAddressFamily() == AddressFamily::IPv4)
        {
            const auto& ipAddr = static_cast<const IPv4Address&>(address);
            if (ipAddr.GetAddress().s_addr != INADDR_ANY)
            {
                std::string iface = ipAddr.GetInterfaceName();
                if (!iface.empty())
                {
                    SetSocketOpt(SOL_SOCKET, SO_BINDTODEVICE, iface.c_str(), iface.length());
                }
            }
        }
#endif

        if (::bind(m_Socket, &address.ToSockAddr(), static_cast<int>(address.GetSize())) == -1)
        {
            return MapOSError(GetLastOSError());
        }

        return SocketResult::OK;
    }

    SocketResult Socket::Bind(const std::string& host, uint16_t port)
    {
        IPv4Address addr(host, port);
        return Bind(addr);
    }

    SocketResult Socket::Connect(const Address& address)
    {
        if (m_Socket == INVALID_SOCKET)
        {
            return SocketResult::SOCKET_NOT_OPEN;
        }

        if (::connect(m_Socket, &address.ToSockAddr(), static_cast<int>(address.GetSize())) == -1)
        {
            return MapOSError(GetLastOSError());
        }

        m_PeerAddress = address.Duplicate();
        return SocketResult::OK;
    }

    SocketResult Socket::Connect(const std::string& host, uint16_t port)
    {
        // DNS resolution
        struct addrinfo hints = {};
        hints.ai_family = static_cast<int>(m_AddrFamily);
        hints.ai_socktype = static_cast<int>(m_SocketType);
        hints.ai_protocol = static_cast<int>(m_Protocol);

        struct addrinfo* results = nullptr;
        std::string portStr = std::to_string(port);

        if (::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &results) != 0)
        {
            return MapOSError(GetLastOSError());
        }

        SocketResult result = SocketResult::CONNECTION_REFUSED;
        for (auto* cur = results; cur != nullptr; cur = cur->ai_next)
        {
            if (cur->ai_family == static_cast<int>(m_AddrFamily))
            {
                result = Connect(Address(*cur->ai_addr));
                if (result == SocketResult::OK)
                {
                    break;
                }
            }
        }

        ::freeaddrinfo(results);
        return result;
    }

    SocketResult Socket::Send(const void* buf, size_t size, size_t* bytesSent, int flags)
    {
        if (bytesSent != nullptr) *bytesSent = 0;

        if (m_Socket == INVALID_SOCKET) return SocketResult::SOCKET_NOT_OPEN;
        if (buf == nullptr || size == 0) return SocketResult::INVALID_ARG;

#ifdef __linux__
        flags |= MSG_NOSIGNAL;
#endif

        // Use select for timeout support (AMD pattern)
        if (m_Timeout > 0)
        {
            fd_set writeset;
            FD_ZERO(&writeset);
            FD_SET(m_Socket, &writeset);

            struct timeval tv = {};
            tv.tv_sec = m_Timeout;

            int ready = ::select(static_cast<int>(m_Socket) + 1, nullptr, &writeset, nullptr, &tv);
            if (ready == -1) return MapOSError(GetLastOSError());
            if (ready == 0)  return SocketResult::CONNECTION_TIMEOUT;
        }

        int sent = ::send(m_Socket, static_cast<const char*>(buf), static_cast<int>(size), flags);
        if (sent == -1)
        {
            return MapOSError(GetLastOSError());
        }

        if (bytesSent != nullptr) *bytesSent = static_cast<size_t>(sent);
        return SocketResult::OK;
    }

    SocketResult Socket::Receive(void* buf, size_t size, size_t* bytesReceived, int flags)
    {
        if (bytesReceived != nullptr) *bytesReceived = 0;

        if (m_Socket == INVALID_SOCKET) return SocketResult::SOCKET_NOT_OPEN;
        if (buf == nullptr || size == 0) return SocketResult::INVALID_ARG;

        int received = ::recv(m_Socket, static_cast<char*>(buf), static_cast<int>(size), flags);
        if (received == -1)
        {
            return MapOSError(GetLastOSError());
        }

        if (received == 0)
        {
            return SocketResult::CONNECTION_CLOSED;
        }

        if (bytesReceived != nullptr) *bytesReceived = static_cast<size_t>(received);
        return SocketResult::OK;
    }

    SocketResult Socket::SetSocketOpt(int level, int option, const void* value, size_t valueSize)
    {
        if (m_Socket == INVALID_SOCKET) return SocketResult::SOCKET_NOT_OPEN;

        if (::setsockopt(m_Socket, level, option, static_cast<const char*>(value), static_cast<int>(valueSize)) != 0)
        {
            return MapOSError(GetLastOSError());
        }

        return SocketResult::OK;
    }

    void Socket::SetTimeout(int seconds)
    {
        m_Timeout = seconds;

#ifdef _WIN32
        DWORD timeoutMs = static_cast<DWORD>(seconds * 1000);
        SetSocketOpt(SOL_SOCKET, SO_RCVTIMEO, &timeoutMs, sizeof(timeoutMs));
        SetSocketOpt(SOL_SOCKET, SO_SNDTIMEO, &timeoutMs, sizeof(timeoutMs));
#else
        struct timeval tv = {};
        tv.tv_sec = seconds;
        SetSocketOpt(SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        SetSocketOpt(SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Error mapping — maps OS error codes to SocketResult
    // AMD equivalent: ssdk::net::Socket::GetError
    // ─────────────────────────────────────────────────────────────────────────

    int Socket::GetLastOSError()
    {
#ifdef _WIN32
        return ::WSAGetLastError();
#else
        return errno;
#endif
    }

    SocketResult Socket::MapOSError(int osError)
    {
        struct ErrorMapping { int native; SocketResult result; };

        static const ErrorMapping mappings[] =
        {
#ifdef _WIN32
            { WSANOTINITIALISED,    SocketResult::NOT_INITIALIZED },
            { WSAENETDOWN,          SocketResult::NETWORK_DOWN },
            { WSAEAFNOSUPPORT,      SocketResult::ADDRESS_FAMILY_NOT_SUPPORTED },
            { WSAEINPROGRESS,       SocketResult::BUSY },
            { WSAEMFILE,            SocketResult::NO_MORE_HANDLES },
            { WSAEINVAL,            SocketResult::INVALID_ARG },
            { WSAENOBUFS,           SocketResult::NO_BUFFER_SPACE },
            { WSAEPROTONOSUPPORT,   SocketResult::PROTOCOL_NOT_SUPPORTED },
            { WSAESOCKTNOSUPPORT,   SocketResult::SOCKET_TYPE_NOT_SUPPORTED },
            { WSAEACCES,            SocketResult::ACCESS_DENIED },
            { WSAENETRESET,         SocketResult::CONNECTION_RESET },
            { WSAECONNRESET,        SocketResult::CONNECTION_RESET },
            { WSAENOTCONN,          SocketResult::SOCKET_NOT_CONNECTED },
            { WSAEOPNOTSUPP,        SocketResult::OPERATION_NOT_SUPPORTED },
            { WSAESHUTDOWN,         SocketResult::SOCKET_SHUTDOWN },
            { WSAEWOULDBLOCK,       SocketResult::SOCKET_WOULD_BLOCK },
            { WSAEMSGSIZE,          SocketResult::MESSAGE_TOO_BIG },
            { WSAEHOSTUNREACH,      SocketResult::DESTINATION_UNREACHABLE },
            { WSAECONNABORTED,      SocketResult::CONNECTION_ABORTED },
            { WSAETIMEDOUT,         SocketResult::CONNECTION_TIMEOUT },
            { WSAEADDRINUSE,        SocketResult::IN_USE },
            { WSAEADDRNOTAVAIL,     SocketResult::INVALID_ADDRESS },
            { WSAECONNREFUSED,      SocketResult::CONNECTION_REFUSED },
#else
            { ENETDOWN,             SocketResult::NETWORK_DOWN },
            { EAFNOSUPPORT,         SocketResult::ADDRESS_FAMILY_NOT_SUPPORTED },
            { ENFILE,               SocketResult::NO_MORE_HANDLES },
            { ENOBUFS,              SocketResult::NO_BUFFER_SPACE },
            { ENOMEM,               SocketResult::NO_BUFFER_SPACE },
            { EPROTONOSUPPORT,      SocketResult::PROTOCOL_NOT_SUPPORTED },
            { EACCES,               SocketResult::ACCESS_DENIED },
            { ENETRESET,            SocketResult::CONNECTION_RESET },
            { ECONNRESET,           SocketResult::CONNECTION_RESET },
            { ENOTCONN,             SocketResult::SOCKET_NOT_CONNECTED },
            { EOPNOTSUPP,           SocketResult::OPERATION_NOT_SUPPORTED },
            { ESHUTDOWN,            SocketResult::SOCKET_SHUTDOWN },
            { EWOULDBLOCK,          SocketResult::SOCKET_WOULD_BLOCK },
            { EMSGSIZE,             SocketResult::MESSAGE_TOO_BIG },
            { EHOSTUNREACH,         SocketResult::DESTINATION_UNREACHABLE },
            { ECONNABORTED,         SocketResult::CONNECTION_ABORTED },
            { ETIMEDOUT,            SocketResult::CONNECTION_TIMEOUT },
            { EADDRINUSE,           SocketResult::IN_USE },
            { EADDRNOTAVAIL,        SocketResult::INVALID_ADDRESS },
            { ECONNREFUSED,         SocketResult::CONNECTION_REFUSED },
            { EPIPE,                SocketResult::END_OF_PIPE },
#endif
        };

        for (const auto& m : mappings)
        {
            if (m.native == osError) return m.result;
        }
        return SocketResult::UNKNOWN_ERROR;
    }

    const char* Socket::GetErrorString(SocketResult result)
    {
        switch (result)
        {
        case SocketResult::OK:                          return "OK";
        case SocketResult::NOT_INITIALIZED:             return "Socket library not initialized";
        case SocketResult::ADDRESS_FAMILY_NOT_SUPPORTED:return "Address family not supported";
        case SocketResult::PROTOCOL_NOT_SUPPORTED:      return "Protocol not supported";
        case SocketResult::OPERATION_NOT_SUPPORTED:     return "Operation not supported";
        case SocketResult::SOCKET_TYPE_NOT_SUPPORTED:   return "Socket type not supported";
        case SocketResult::INVALID_ARG:                 return "Invalid argument";
        case SocketResult::INVALID_ADDRESS:             return "Invalid address";
        case SocketResult::BUSY:                        return "Busy";
        case SocketResult::IN_USE:                      return "Address in use";
        case SocketResult::NETWORK_DOWN:                return "Network down";
        case SocketResult::NO_MORE_HANDLES:             return "No more handles";
        case SocketResult::NO_BUFFER_SPACE:             return "No buffer space";
        case SocketResult::ACCESS_DENIED:               return "Access denied";
        case SocketResult::SOCKET_NOT_OPEN:             return "Socket not open";
        case SocketResult::SOCKET_ALREADY_OPEN:         return "Socket already open";
        case SocketResult::SOCKET_NOT_CONNECTED:        return "Socket not connected";
        case SocketResult::SOCKET_SHUTDOWN:             return "Socket shutdown";
        case SocketResult::SOCKET_WOULD_BLOCK:          return "Would block";
        case SocketResult::MESSAGE_TOO_BIG:             return "Message too big";
        case SocketResult::DESTINATION_UNREACHABLE:     return "Destination unreachable";
        case SocketResult::CONNECTION_ABORTED:          return "Connection aborted";
        case SocketResult::CONNECTION_RESET:            return "Connection reset";
        case SocketResult::CONNECTION_TIMEOUT:          return "Connection timeout";
        case SocketResult::CONNECTION_CLOSED:           return "Connection closed";
        case SocketResult::CONNECTION_REFUSED:          return "Connection refused";
        case SocketResult::END_OF_PIPE:                 return "End of pipe";
        default:                                        return "Unknown error";
        }
    }

} // namespace nsdk::net
