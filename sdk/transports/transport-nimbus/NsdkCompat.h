/*
 * NimbusStream SDK — Namespace Compatibility Header
 *
 * AMD's transport-amd code lives in ssdk::transport_amd and references
 * net:: types (Url, Client, ClientSession, DatagramClient, StreamClient,
 * Session, Socket) which resolve to ssdk::net:: because AMD's build
 * includes "net/DatagramClient.h" etc. at the top level.
 *
 * Our transport-nimbus code lives in nsdk::transport_nimbus. Unqualified
 * "net::" inside that namespace resolves to nsdk::transport_nimbus::net::
 * which doesn't exist. This header creates the namespace alias so all
 * transport-nimbus headers and sources can use net:: naturally.
 *
 * Include this header BEFORE any transport-nimbus headers.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

// Include the net layer headers that transport-nimbus depends on
#include "net/Url.h"
#include "net/ClientSession.h"
#include "net/StreamClientSession.h"
#include "net/DatagramClient.h"
#include "net/DatagramClientSession.h"
#include "net/StreamClient.h"
#include "net/StreamServer.h"
#include "net/Session.h"
#include "net/Socket.h"
#include "net/SocketAddress.h"

// Create namespace alias: net:: → ::nsdk::net:: inside transport_nimbus
namespace nsdk::transport_nimbus
{
    namespace net = ::nsdk::net;
}

// NSocketAddress — used by FlowCtrlProtocol.h and DgramClientSessionFlowCtrl.h
// AMD uses net::Socket::Address. We alias it.
namespace nsdk::transport_nimbus
{
    using NSocketAddress = ::nsdk::net::Socket::Address;
}

// Network byte order functions — needed by FlowCtrlProtocol.h
#ifdef _WIN32
    #include <winsock2.h>
#else
    #include <arpa/inet.h>
#endif
