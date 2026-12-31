/*
 * NimbusStream SDK — Low-Level Client
 *
 * File #12 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/TransportClient.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "TransportSession.h"
#include "Codec.h"

#include <string>
#include <memory>
#include <ctime>

namespace nsdk::transport_nimbus
{
    class ServerParameters
    {
    public:
        typedef std::shared_ptr<ServerParameters> Ptr;
        virtual ~ServerParameters() = default;

        virtual const char* GetName() const = 0;
        virtual const char* GetUrl() const = 0;
        virtual int32_t     GetVersion() const = 0;
        virtual size_t      GetDatagramSize() const = 0;
        virtual bool        GetEncryption() const = 0;
        virtual const char* GetOsName() const = 0;

        virtual bool GetOptionBool(const char* name, bool& value) const = 0;
        virtual bool GetOptionUInt32(const char* name, uint32_t& value) const = 0;
        virtual bool GetOptionInt32(const char* name, int32_t& value) const = 0;
        virtual bool GetOptionInt64(const char* name, int64_t& value) const = 0;
        virtual bool GetOptionFloat(const char* name, float& value) const = 0;
        virtual bool GetOptionSize(const char* name, NSize& value) const = 0;
        virtual bool GetOptionRect(const char* name, NRect& value) const = 0;
        virtual bool GetOptionRate(const char* name, NRate& value) const = 0;
        virtual bool GetOptionString(const char* name, std::string& value) const = 0;
    };

    class ServerEnumCallback
    {
    public:
        enum class DiscoveryCtrl { CONTINUE, ABORT };
        virtual DiscoveryCtrl OnServerDiscovered(ServerParameters* server) = 0;
        virtual DiscoveryCtrl OnConnectionRefused() = 0;
    };

    class Client
    {
    public:
        typedef std::shared_ptr<Client> Ptr;
        virtual ~Client() = default;

        virtual transport_common::Result EnumerateServers(const char* clientID, unsigned short port,
                                                          time_t timeoutSec, size_t* const numOfServers,
                                                          ServerEnumCallback* callback) = 0;
        virtual transport_common::Result GetServerParameters(size_t serverIdx, ServerParameters** params) = 0;
        virtual transport_common::Result QueryServerInfo(const char* clientID, const char* url,
                                                         unsigned short port, time_t timeout,
                                                         ServerEnumCallback* callback) = 0;
        virtual transport_common::Result ConnectToServerAndQueryParameters(const char* url, const char* clientID,
                                                                           Session** session,
                                                                           ServerParameters** params) = 0;
        virtual transport_common::Result SetTimeout(time_t timeoutSec) = 0;
        virtual transport_common::Result AddVideoCodec(const VideoCodec& codec) = 0;
        virtual transport_common::Result AddAudioCodec(const AudioCodec& codec) = 0;
        virtual transport_common::Result Activate() = 0;
        virtual transport_common::Result Deactivate() = 0;
    };

} // namespace nsdk::transport_nimbus
