/*
 * NimbusStream SDK — Network Initializer (Winsock2 / POSIX)
 * AMD ref: sdk/net/Initializer.h (ssdk::net::Initializer)
 * Namespace: nsdk::net
 *
 * RAII wrapper for Winsock2 WSAStartup/WSACleanup on Windows.
 * No-op on Linux/POSIX where sockets are always available.
 * Thread-safe via internal atomic ref count + mutex.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

namespace nsdk::net
{
    class Initializer
    {
    protected:
        Initializer();
        ~Initializer();

    private:
        Initializer(const Initializer&) = delete;
        Initializer& operator=(const Initializer&) = delete;
    };

} // namespace nsdk::net
