/*
 * NimbusStream SDK — Network Initializer (Implementation)
 * AMD ref: sdk/net/Initializer.cpp (ssdk::net::Initializer)
 * Namespace: nsdk::net
 *
 * Reference-counted Winsock2 initialization. First Socket construction
 * calls WSAStartup, last destruction calls WSACleanup.
 * Thread-safe via std::atomic + std::recursive_mutex for WSA calls.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Initializer.h"

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <WinSock2.h>
    #pragma comment(lib, "ws2_32.lib")
#endif

#include <atomic>
#include <mutex>

namespace nsdk::net
{
    static std::atomic<int> s_RefCount{0};
    static std::recursive_mutex       s_InitMutex;

    Initializer::Initializer()
    {
        std::lock_guard<std::recursive_mutex> lock(s_InitMutex);
        if (s_RefCount.fetch_add(1) == 0)
        {
#ifdef _WIN32
            WSADATA wsaData;
            ::WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif
        }
    }

    Initializer::~Initializer()
    {
        std::lock_guard<std::recursive_mutex> lock(s_InitMutex);
        if (s_RefCount.fetch_sub(1) == 1)
        {
#ifdef _WIN32
            ::WSACleanup();
#endif
        }
    }

} // namespace nsdk::net
