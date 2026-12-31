/*
 * NimbusStream SDK — Transport Server Public Interface
 *
 * AMD reference: sdk/transports/transport-amd/TransportServer.h (122 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's TransportServer.h defines:
 *   - OnFillOptionsCallback: callback for filling server options in HelloResponse
 *   - OnClientConnectCallback: callback for discovery/connection authorization
 *   - Server: abstract server interface (SetName, Activate, Deactivate, etc.)
 *   - Datagram monitoring property externs (DATAGRAM_MSG_INTERVAL, etc.)
 *   - Statistics property externs (latency, bandwidth, FPS, etc.)
 *
 * NimbusStream changes:
 *   - amf::AMFPropertyStorageEx -> removed (use typed getters/setters)
 *   - AMF_DECLARE_IID -> removed (no COM-style interfaces)
 *   - -> removed
 *   - npts -> npts, float -> float, int64_t -> int64_t
 *   - Same callback interfaces, same property names
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "TransportSession.h"
#include "messages/service/Connect.h"

#include <memory>
#include <ctime>

namespace nsdk::transport_nimbus
{
    // =========================================================================
    // OnFillOptionsCallback — called to populate HelloResponse options
    // =========================================================================
    class OnFillOptionsCallback
    {
    public:
        virtual transport_common::Result OnFillOptions(bool discovery, Session* session, void* options) = 0;
    };

    // =========================================================================
    // OnClientConnectCallback — called for discovery/connection authorization
    // =========================================================================
    class OnClientConnectCallback
    {
    public:
        virtual transport_common::Result OnDiscovery(Session* session) = 0;
        virtual transport_common::Result OnClientConnected(Session* session) = 0;
        virtual bool AuthorizeDiscoveryRequest(Session* session, const char* deviceID) = 0;
        virtual bool AuthorizeConnectionRequest(Session* session, const char* deviceID) = 0;
    };

    // =========================================================================
    // Server — abstract server interface
    //
    // AMD: nsdk::transport_amd::Server (inherits AMFPropertyStorageEx)
    // NimbusStream: pure virtual interface with typed methods
    // =========================================================================
    class Server
    {
    public:
        typedef std::shared_ptr<Server> Ptr;

        virtual ~Server() = default;

        virtual transport_common::Result SetName(const char* name) = 0;
        virtual transport_common::Result SetDatagramSize(size_t size) = 0;

        // Run the server in a thread
        virtual transport_common::Result Activate(const char* url, OnClientConnectCallback* connectCallback) = 0;
        virtual transport_common::Result Deactivate() = 0;

        virtual transport_common::Result SetOptionProvider(OnFillOptionsCallback* provider) = 0;
        virtual void SetSessionTimeoutEnabled(bool timeoutEnabled) = 0;
    };

    // =========================================================================
    // Server properties — datagram monitoring
    // =========================================================================
    extern const char* DATAGRAM_MSG_INTERVAL;            // int64_t; default = 10; interval in seconds for monitoring lost messages
    extern const char* DATAGRAM_LOST_MSG_THRESHOLD;      // int64_t; default = 10; lost message count threshold
    extern const char* DATAGRAM_TURNING_POINT_THRESHOLD; // int64_t; default = 20; turning point threshold for optimal fragment size

    // =========================================================================
    // Statistics properties
    // =========================================================================
    extern const char* STATISTICS_FULL_LATENCY;              // float; complete latency for the video frame (ms)
    extern const char* STATISTICS_SERVER_LATENCY;            // float; complete latency on the server side (ms)
    extern const char* STATISTICS_ENCODER_LATENCY;           // float; latency added by encoding (ms)
    extern const char* STATISTICS_CLIENT_LATENCY;            // float; complete latency on the client side (ms)
    extern const char* STATISTICS_NETWORK_LATENCY;           // float; latency added by network transport (ms)
    extern const char* STATISTICS_DECODER_LATENCY;           // float; latency added by decoding (ms)
    extern const char* STATISTICS_ENCODER_QUEUE_DEPTH;       // int64_t; frames pending in encoder queue
    extern const char* STATISTICS_DECODER_QUEUE_DEPTH;       // int64_t; frames pending in decoder queue
    extern const char* STATISTICS_ENCRYPTION_LATENCY;        // float; latency added by encryption (ms)
    extern const char* STATISTICS_DECRYPTION_LATENCY;        // float; latency added by decryption (ms)
    extern const char* STATISTICS_CLIENT_ENCRYPTION_LATENCY; // float; encryption latency on client (ms)
    extern const char* STATISTICS_CLIENT_DECRYPTION_LATENCY; // float; decryption latency on client (ms)
    extern const char* STATISTICS_UPDATE_TIME;               // npts; time of last update in 100ns units

    extern const char* STATISTICS_BANDWIDTH_VIDEO_OUT;       // float; video out bandwidth (bps)
    extern const char* STATISTICS_BANDWIDTH_VIDEO_IN;        // float; video in bandwidth (bps)
    extern const char* STATISTICS_VIDEO_SEND_TIME;           // float; average time in send_to (ms)
    extern const char* STATISTICS_VIDEO_FPS_AT_TX;           // float; real fps at transmission point
    extern const char* STATISTICS_VIDEO_FPS_AT_RX;           // float; real fps at receive point
    extern const char* STATISTICS_BANDWIDTH_AUDIO_OUT;       // float; audio out bandwidth (bps)
    extern const char* STATISTICS_BANDWIDTH_AUDIO_IN;        // float; audio in bandwidth (bps)
    extern const char* STATISTICS_AUDIO_SEND_TIME;           // float; average time in send_to (ms)
    extern const char* STATISTICS_BANDWIDTH_CTRL_OUT;        // float; sensors out bandwidth (bps)
    extern const char* STATISTICS_BANDWIDTH_CTRL_IN;         // float; controllers/kbd/mouse bandwidth (bps)
    extern const char* STATISTICS_CTRL_SEND_TIME;            // float; average time in send_to (ms)
    extern const char* STATISTICS_BANDWIDTH_USER_OUT;        // float; user messages out bandwidth (bps)
    extern const char* STATISTICS_BANDWIDTH_USER_IN;         // float; user messages in bandwidth (bps)
    extern const char* STATISTICS_USER_SEND_TIME;            // float; average time in send_to (ms)
    extern const char* STATISTICS_TOTAL_SEND_TIME;           // float; average time in send_to (ms)
    extern const char* STATISTICS_BANDWIDTH_TOTAL_OUT;       // float; total messages out bandwidth (bps)
    extern const char* STATISTICS_BANDWIDTH_TOTAL_IN;        // float; total messages in bandwidth (bps)
    extern const char* STATISTICS_BANDWIDTH_ESTIMATE;        // float; estimated total network bandwidth (bps)
    extern const char* STATISTICS_FORCE_IDR_REQ_COUNT;       // int64_t; count of ForceIDR requests since last stats
    extern const char* STATISTICS_SLOW_SEND_COUNT;           // int64_t; count of sends > 50ms
    extern const char* STATISTICS_WORST_SEND_TIME;           // float; worst send time (ms)

    extern const char* STATISTICS_AV_DESYNC;                 // float; average audio-video desync (ms)

    extern const char* STATISTICS_LOCAL_UPDATE_TIME;         // npts; time of last local update in 100ns units

    extern const char* STATISTICS_TICK_PERIOD;               // npts; minimum period of ticks sent to client

    extern const char* STATISTICS_SERVER_GPU_CLK;            // float; server GPU core clock (MHz)
    extern const char* STATISTICS_SERVER_GPU_USAGE;          // float; server GPU utilization (%)
    extern const char* STATISTICS_SERVER_GPU_TEMP;           // float; server GPU temperature (C)
    extern const char* STATISTICS_SERVER_CPU_CLK;            // float; server CPU core clock (MHz)
    extern const char* STATISTICS_SERVER_CPU_TEMP;           // float; server CPU temperature (C)
    extern const char* SERVER_STATISTICS_PERIOD;             // npts; default = 3 seconds; period for server GPU stats

    // =========================================================================
    // Factory functions
    // =========================================================================

    /// Create a legacy UDP/TCP server transport (AMD-compatible)
    std::shared_ptr<transport_common::ServerTransport> CreateServerTransport();

    /// Create a WebRTC server transport (NimbusStream preferred)
    std::shared_ptr<transport_common::ServerTransport> CreateWebRTCServerTransport();

} // namespace nsdk::transport_nimbus
