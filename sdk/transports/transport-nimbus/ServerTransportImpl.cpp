/*
 * NimbusStream SDK — Server Transport Implementation
 *
 * AMD reference: sdk/transports/transport-amd/ServerTransportImpl.cpp (1443 lines, 72KB)
 * Namespace: nsdk::transport_nimbus
 *
 * AMD's ServerTransportImpl.cpp implements:
 *   - Start/Shutdown lifecycle with WSAStartup (Win), server activation
 *   - Session management: subscriber map, session monitor thread
 *   - Service message routing: START, STOP, UPDATE, STAT_LATENCY, FORCE_IDR
 *   - Video: SendVideoInit (extradata + init block), SendVideoFrame (VideoData + frame buffer)
 *   - Audio: SendAudioInit, SendAudioBuffer (same pattern as video)
 *   - Controller: SendControllerEvent to all subscribers
 *   - Cursor: SetCursor (bitmap serialization), MoveCursor, HideCursor
 *   - Sensor input: OnSensorsInMessage with DeviceEvent parsing
 *   - Stats: OnServiceStatLatency with latency breakdown
 *   - Discovery: OnDiscoveryRequest, OnConnectionRequest callbacks
 *   - Security: SetSessionSecurity with cipher passphrase
 *   - Session monitor: timeout thread checking subscriber activity
 *
 * NimbusStream: Same architecture, nsdk types instead of AMF types.
 * Uses NByteArray instead of AMFByteArray, std::recursive_mutex instead of AMFLock.
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #pragma comment(lib, "ws2_32.lib")
#else
    #include <unistd.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <netdb.h>
#endif

#include "ServerTransportImpl.h"
#include "Channels.h"
#include "Subscriber.h"
#include "messages/service/StartStop.h"
#include "messages/service/Update.h"
#include "messages/service/Stats.h"
#include "messages/service/GenericMessage.h"
#include "messages/video/VideoInit.h"
#include "messages/video/VideoData.h"
#include "messages/video/Cursor.h"
#include "messages/audio/AudioInit.h"
#include "messages/audio/AudioData.h"
#include "messages/sensors/DeviceEvent.h"

#include "../../util/encryption/NCipher.h"
#include "NLog.h"

#include <sstream>
#include <chrono>
#include <cstring>
#include <algorithm>

// Default parameter values (matching AMD)
static constexpr const int64_t DATAGRAM_MSG_INTERVAL            = 10;
static constexpr const int64_t DATAGRAM_LOST_MSG_THRESHOLD      = 10;
static constexpr const int64_t DATAGRAM_TURNING_POINT_THRESHOLD = 20;
static constexpr const int64_t SUBSCRIBER_CONNECTION_TIMEOUT    = 30;

namespace nsdk::transport_nimbus
{
    // Alias so unqualified net:: resolves to ::nsdk::net::
    namespace net = ::nsdk::net;

    using namespace nsdk::transport_common;
    using DisconnectReason = ServerTransport::ConnectionManagerCallback::DisconnectReason;


    // =========================================================================
    // ServerInitParametersNimbus
    // =========================================================================

    ServerTransportImpl::ServerInitParametersNimbus::ServerInitParametersNimbus()
    {
    }

    // =========================================================================
    // Constructor / Destructor
    // =========================================================================

    ServerTransportImpl::ServerTransportImpl()
    {
    }

    ServerTransportImpl::~ServerTransportImpl()
    {
        if (m_Initialized)
        {
            Shutdown();
        }
    }

    // =========================================================================
    // Start — Initialize server and begin listening
    //
    // AMD: Casts params to ServerInitParametersAmd, creates ServerImpl,
    //      calls WSAStartup on Windows, builds URL from network type + bind
    //      interface + port, sets datagram size, activates server, starts
    //      session monitor thread.
    // =========================================================================

    Result ServerTransportImpl::Start(const ServerInitParameters& params)
    {
        if (m_Initialized)
        {
            return Result::OK;  // Already initialized
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_Stop = false;
        }

        // Cast to our concrete params type
        // static_cast: libwebrtc requires -fno-rtti, so dynamic_cast is unavailable.
        // The caller is responsible for passing the correct type.
        m_InitParams = static_cast<const ServerInitParametersNimbus&>(params);

#ifdef _WIN32
        // Initialize Winsock
        WSADATA wsaData;
        WORD wVersionRequested = MAKEWORD(2, 2);
        int err = ::WSAStartup(wVersionRequested, &wsaData);
        if (err != 0)
        {
            return Result::FAIL;
        }
#endif

        // Build server URL from network type + bind interface + port
        if (m_InitParams.GetNetwork())
        {
            m_pServer = std::make_shared<ServerImpl>();
            if (!m_pServer)
            {
                return Result::FAIL;
            }

            m_pServer->SetOptionProvider(this);
            m_pServer->SetServerTransport(this);

            std::stringstream url;
            switch (m_InitParams.GetNetworkType())
            {
            case ServerTransport::NETWORK_TYPE::NETWORK_UDP:
                url << "UDP://";
                break;
            case ServerTransport::NETWORK_TYPE::NETWORK_TCP:
                url << "TCP://";
                break;
            case ServerTransport::NETWORK_TYPE::NETWORK_WEBRTC:
                url << "WEBRTC://";
                break;
            }
            url << m_InitParams.GetBindInterface() << ':' << m_InitParams.GetPort();

            // Set server hostname
            std::string hostName = m_InitParams.GetHostName();
            if (hostName.empty())
            {
                char hostNameDefault[256] = {};
                ::gethostname(hostNameDefault, sizeof(hostNameDefault));
                hostName = hostNameDefault;
            }
            m_pServer->SetName(hostName.c_str());
            m_pServer->SetDatagramSize(m_InitParams.GetDatagramSize());

            // Activate server (bind + listen)
            Result serverStatus = m_pServer->Activate(url.str().c_str(), this);
            if (serverStatus != Result::OK)
            {
                return Result::FAIL;
            }
        }

        // Record initialization time
        m_InitParams.SetAppInitTime(
            static_cast<int64_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()))
        );

        // Start session monitor thread
        m_SessionMonitorRunning = true;
        m_SessionMonitorThread = std::thread(&ServerTransportImpl::SessionMonitorLoop, this);

        m_Initialized = true;
        return Result::OK;
    }

    // =========================================================================
    // Shutdown — Stop server and disconnect all sessions
    //
    // AMD: Sets m_Initialized=false, deactivates server, disconnects all
    //      sessions, stops session monitor, clears ciphers, WSACleanup.
    // =========================================================================

    Result ServerTransportImpl::Shutdown()
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (!m_Initialized)
            {
                return Result::OK;
            }
            m_Initialized = false;
            m_Stop = true;
        }

        // Stop session monitor thread
        m_SessionMonitorRunning = false;
        if (m_SessionMonitorThread.joinable())
        {
            m_SessionMonitorThread.join();
        }

        // Deactivate server
        if (m_pServer)
        {
            m_pServer->Deactivate();
        }

        // Disconnect all sessions
        DisconnectAllSessions();

        // Clear server
        m_pServer.reset();

        // Clear ciphers
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_Ciphers.clear();
        }

#ifdef _WIN32
        ::WSACleanup();
#endif

        return Result::OK;
    }

    // =========================================================================
    // Session Management
    // =========================================================================

    size_t ServerTransportImpl::GetActiveConnectionCount() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Subscribers.size();
    }

    bool ServerTransportImpl::IsSessionActive(SessionHandle session) const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto it = m_Sessions.find(session);
        if (it == m_Sessions.end())
        {
            return false;
        }
        return FindSubscriber(it->second) != nullptr;
    }

    Result ServerTransportImpl::Disconnect(SessionHandle session) noexcept
    {
        Session* pSession = nullptr;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Sessions.find(session);
            if (it != m_Sessions.end())
            {
                pSession = it->second;
            }
        }

        if (pSession == nullptr)
        {
            return Result::NOT_FOUND;
        }

        bool deleted = DeleteSubscriber(pSession, DisconnectReason::CLIENT_DISCONNECTED);
        if (deleted)
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_Sessions.erase(session);
        }
        return deleted ? Result::OK : Result::FAIL;
    }

    Result ServerTransportImpl::DisconnectAllSessions() noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        auto* pCMCallback = m_InitParams.GetConnectionManagerCallback();
        for (auto& [session, subscriber] : m_Subscribers)
        {
            if (pCMCallback != nullptr)
            {
                SessionHandle hSession = session->GetSessionHandle();
                pCMCallback->OnClientDisconnected(hSession, DisconnectReason::CLIENT_DISCONNECTED);
            }
        }
        m_Subscribers.clear();
        m_Sessions.clear();

        return Result::OK;
    }


    // =========================================================================
    // Service Message Routing
    //
    // AMD: OnServiceMessage dispatches by opcode: START, STOP, UPDATE,
    //      STAT_LATENCY, FORCE_IDR, TRACKABLE_DEVICE_CAPS
    // =========================================================================

    void ServerTransportImpl::OnServiceMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber)
    {
        fprintf(stderr, "[ServerTransport] OnServiceMessage: opcode=0x%02X len=%zu subscriber=%s\n",
            opcode, len, pSubscriber ? "FOUND" : "NULL");
        fflush(stderr);

        if (pSubscriber == nullptr)
        {
            fprintf(stderr, "[ServerTransport] OnServiceMessage: DROPPED — subscriber is null\n");
            fflush(stderr);
            return;
        }

        switch (static_cast<SERVICE_OP_CODE>(opcode))
        {
        case SERVICE_OP_CODE::START:
            OnServiceStart(session, msg, len, pSubscriber);
            break;
        case SERVICE_OP_CODE::STOP:
            OnServiceStop(session);
            break;
        case SERVICE_OP_CODE::UPDATE:
            OnServiceUpdate(session, msg, len, pSubscriber);
            break;
        case SERVICE_OP_CODE::STAT_LATENCY:
            OnServiceStatLatency(session, msg, len);
            break;
        case SERVICE_OP_CODE::FORCE_IDR:
            ForceKeyFrame(session, msg, len, pSubscriber);
            break;
        case SERVICE_OP_CODE::TRACKABLE_DEVICE_CAPS:
            // Trackable device caps — handled in future
            break;
        default:
            break;
        }
    }

    // =========================================================================
    // OnServiceStart — Client subscribes to video/audio streams
    //
    // AMD: Parses StartRequest JSON, sets video/audio init ack flags,
    //      calls OnVideoStreamSubscribed / OnAudioStreamSubscribed callbacks.
    // =========================================================================

    void ServerTransportImpl::OnServiceStart(Session* session, const void* msg, size_t len, Subscriber::Ptr pSubscriber)
    {
        fprintf(stderr, "[ServerTransport] OnServiceStart: session=%p subscriber=%p len=%zu\n",
            (void*)session, (void*)pSubscriber.get(), len);
        fflush(stderr);

        if (session == nullptr || pSubscriber == nullptr)
        {
            fprintf(stderr, "[ServerTransport] OnServiceStart: DROPPED null session/subscriber\n");
            fflush(stderr);
            return;
        }

        StartRequest start;
        if (!start.ParseBuffer(msg, len))
        {
            fprintf(stderr, "[ServerTransport] OnServiceStart: ParseBuffer FAILED\n");
            fflush(stderr);
            return;
        }

        fprintf(stderr, "[ServerTransport] OnServiceStart: videoStreamID=%lld audioStreamID=%lld\n",
            (long long)start.GetVideoStreamID(), (long long)start.GetAudioStreamID());
        fflush(stderr);

        pSubscriber->WaitForVideoInitAck(start.IsVideoInitAckRequired());
        pSubscriber->WaitForAudioInitAck(start.IsAudioInitAckRequired());

        auto* pVSCallback = m_InitParams.GetVideoSenderCallback();
        auto* pASCallback = m_InitParams.GetAudioSenderCallback();
        SessionHandle hSession = session->GetSessionHandle();

        fprintf(stderr, "[ServerTransport] OnServiceStart: pVSCallback=%p pASCallback=%p\n",
            (void*)pVSCallback, (void*)pASCallback);
        fflush(stderr);

        if (pVSCallback != nullptr && start.GetVideoStreamID() != INVALID_STREAM)
        {
            fprintf(stderr, "[ServerTransport] Calling OnVideoStreamSubscribed session=%lld stream=%lld\n",
                (long long)hSession, (long long)start.GetVideoStreamID());
            fflush(stderr);
            pVSCallback->OnVideoStreamSubscribed(hSession, start.GetVideoStreamID());
            fprintf(stderr, "[ServerTransport] OnVideoStreamSubscribed returned\n");
            fflush(stderr);
        }
        if (pASCallback != nullptr && start.GetAudioStreamID() != INVALID_STREAM)
        {
            fprintf(stderr, "[ServerTransport] Calling OnAudioStreamSubscribed session=%lld stream=%lld\n",
                (long long)hSession, (long long)start.GetAudioStreamID());
            fflush(stderr);
            pASCallback->OnAudioStreamSubscribed(hSession, start.GetAudioStreamID());
            fprintf(stderr, "[ServerTransport] OnAudioStreamSubscribed returned\n");
            fflush(stderr);
        }

        fprintf(stderr, "[ServerTransport] OnServiceStart: DONE\n");
        fflush(stderr);
    }

    // =========================================================================
    // OnServiceStop — Client disconnects
    // =========================================================================

    void ServerTransportImpl::OnServiceStop(Session* session)
    {
        DeleteSubscriber(session, DisconnectReason::CLIENT_DISCONNECTED);
    }

    // =========================================================================
    // OnServiceUpdate — Client requests bitrate/framerate/resolution change
    //
    // AMD: Parses UpdateRequest JSON, compares with current values,
    //      calls OnBitrateChangeReceiverRequest / OnFramerateChangeReceiverRequest /
    //      OnResolutionChangeReceiverRequest if changed.
    // =========================================================================

    void ServerTransportImpl::OnServiceUpdate(Session* session, const void* msg, size_t len, Subscriber::Ptr pSubscriber)
    {
        if (session == nullptr || pSubscriber == nullptr)
        {
            return;
        }

        auto* pVSCallback = m_InitParams.GetVideoSenderCallback();
        if (pVSCallback == nullptr)
        {
            return;
        }

        UpdateRequest request;
        if (!request.ParseBuffer(msg, len))
        {
            return;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        SessionHandle hSession = session->GetSessionHandle();
        StreamID streamID = request.GetStreamID();

        // Framerate change
        float frameRate = request.GetFrameRate();
        if (frameRate != 0.0f && frameRate != m_CurrentFrameRate)
        {
            pVSCallback->OnFramerateChangeReceiverRequest(hSession, streamID, frameRate);
            m_CurrentFrameRate = frameRate;
        }

        // Bitrate change
        int64_t bitrate = request.GetBitrate();
        if (bitrate > 0 && bitrate != m_CurrentBitrate)
        {
            pVSCallback->OnBitrateChangeReceiverRequest(hSession, streamID, bitrate);
            m_CurrentBitrate = bitrate;
        }

        // Resolution change
        NSize resolution = request.GetResolution();
        if (resolution.width > 0 && resolution.height > 0 &&
            (resolution.width != m_CurrentResolution.width || resolution.height != m_CurrentResolution.height))
        {
            pVSCallback->OnResolutionChangeReceiverRequest(hSession, streamID, resolution);
            m_CurrentResolution = resolution;
        }
    }

    // =========================================================================
    // OnServiceStatLatency — Client sends QoS stats
    //
    // AMD: Parses Statistics JSON, updates subscriber stats, builds
    //      VideoStatsCallback::Stats struct, calls OnVideoStats callback.
    // =========================================================================

    void ServerTransportImpl::OnServiceStatLatency(Session* session, const void* msg, size_t len)
    {
        Subscriber::Ptr pSubscriber = FindSubscriber(session);
        if (pSubscriber == nullptr)
        {
            return;
        }

        Statistics request;
        if (!request.ParseBuffer(msg, len))
        {
            return;
        }

        pSubscriber->UpdateStatsFromClient(request);

        auto* pStatsCallback = m_InitParams.GetVideoStatsCallback();
        if (pStatsCallback != nullptr)
        {
            StatsPropertyMap statsMap;
            pSubscriber->GetSessionStatistics(&statsMap);

            VideoStatsCallback::Stats stats = {};
            auto getFloat = [&](const char* key) -> float {
                auto it = statsMap.find(key);
                return (it != statsMap.end()) ? it->second : 0.0f;
            };
            stats.fullLatency = getFloat("FullLatency");
            stats.serverLatency = getFloat("ServerLatency");
            stats.encoderLatency = getFloat("EncoderLatency");
            stats.clientLatency = getFloat("ClientLatency");
            stats.networkLatency = getFloat("NetworkLatency");
            stats.decoderLatency = getFloat("DecoderLatency");
            stats.decoderQueueDepth = static_cast<int64_t>(getFloat("DecoderQueueDepth"));
            stats.keyFrameReqCount = static_cast<int64_t>(getFloat("ForceIDRReqCount"));
            stats.receiverFramerate = getFloat("VideoFpsAtRx");
            stats.avgSendTime = getFloat("TotalSendTime");

            pStatsCallback->OnVideoStats(session->GetSessionHandle(), request.GetStreamID(), stats);
        }
    }

    // =========================================================================
    // ForceKeyFrame — Client requests IDR frame
    //
    // AMD: Parses VideoForceUpdate JSON, calls OnForceUpdateRequest callback,
    //      marks subscriber as needing IDR.
    // =========================================================================

    void ServerTransportImpl::ForceKeyFrame(Session* session, const void* msg, size_t len, Subscriber::Ptr pSubscriber)
    {
        if (session == nullptr)
        {
            return;
        }

        VideoForceUpdate request;
        if (!request.ParseBuffer(msg, len))
        {
            return;
        }

        auto* pVSCallback = m_InitParams.GetVideoSenderCallback();
        if (pVSCallback != nullptr)
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Subscribers.find(session);
            if (it != m_Subscribers.end())
            {
                pVSCallback->OnForceUpdateRequest(request.GetStreamID());
            }
        }

        if (pSubscriber != nullptr)
        {
            pSubscriber->ForceIDRFrame();
        }
    }


    // =========================================================================
    // SendVideoInit — Send codec init block (SPS+PPS) to a client
    //
    // AMD: Builds VideoInit JSON + appends raw init block bytes,
    //      finds subscriber by session handle, transmits on VIDEO_OUT channel,
    //      sets video init sent time, marks subscriber waiting for IDR.
    //      If client doesn't require init ack, calls OnReadyToReceiveVideo immediately.
    // =========================================================================

    Result ServerTransportImpl::SendVideoInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID,
                                              const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                                              bool stereoscopic, bool foveated, const void* initBlock, size_t initBlockSize)
    {
        if (initID == -1 || codec == nullptr)
        {
            return Result::FAIL;
        }

        // Build VideoInit message (JSON header)
        VideoInit videoInit(initID, codec, streamResolution.width, streamResolution.height, viewport, foveated, bitDepth, streamID);

        // Allocate buffer: JSON header + null separator + raw init block
        NByteArray videoExtradata;
        videoExtradata.resize(videoInit.GetSendSize() + 1 + initBlockSize);
        uint8_t* data = videoExtradata.data();

        // Copy JSON header
        std::memcpy(data, videoInit.GetSendData(), videoInit.GetSendSize());
        data += videoInit.GetSendSize();

        // Null separator between JSON and binary data
        *data++ = 0;

        // Copy raw init block (SPS+PPS for H.264, VPS+SPS+PPS for HEVC, sequence header for AV1)
        if (initBlock != nullptr && initBlockSize > 0)
        {
            std::memcpy(data, initBlock, initBlockSize);
        }

        // Find subscriber and transmit
        Subscriber::Ptr pSubscriber;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Sessions.find(session);
            if (it != m_Sessions.end())
            {
                pSubscriber = FindSubscriber(it->second);
            }
        }

        if (pSubscriber != nullptr)
        {
            pSubscriber->SetVideoInitSentTime(HighPrecisionClock());
            pSubscriber->WaitForIDR(true);
            pSubscriber->SetEncoderStereo(stereoscopic);
            pSubscriber->TransmitMessage(Channel::VIDEO_OUT, videoExtradata.data(), videoExtradata.size());

            // If client doesn't require init ack, signal ready immediately
            auto* pVSCallback = m_InitParams.GetVideoSenderCallback();
            if (!pSubscriber->WaitForVideoInitAck() && pVSCallback != nullptr)
            {
                pVSCallback->OnReadyToReceiveVideo(session, streamID, initID);
            }
        }

        return Result::OK;
    }

    // =========================================================================
    // SendVideoFrame — Send encoded video frame to a client
    //
    // AMD: Calculates frame buffer size, extracts pts/originPts/latencies
    //      from subframe properties, builds VideoData JSON header,
    //      allocates buffer (JSON + null + frame data), calls ConstructFrame
    //      to copy all subframes into contiguous buffer, finds subscriber,
    //      transmits on VIDEO_OUT channel.
    // =========================================================================

    Result ServerTransportImpl::SendVideoFrame(SessionHandle session, StreamID /*streamID*/, const TransmittableVideoFrame& frame)
    {
        // Calculate total frame buffer size
        size_t frameBufSize = frame.CalculateRequiredBufferSize();

        // Extract timing info
        npts pts = frame.GetPts();
        npts originPts = frame.GetOriginPts();
        npts ptsServerLatency = 0;
        npts ptsEncoderLatency = 0;
        npts ptsLastSendDuration = 0;

        // Get encoder latency from first subframe properties (if available)
        size_t subframeCnt = frame.GetSubframeCount();
        if (subframeCnt > 0)
        {
            NBufferPtr inputFrame;
            frame.GetSubframeBuffer(0, &inputFrame);
            if (inputFrame)
            {
                // NBuffer doesn't have properties — encoder latency is tracked
                // externally by the video pipeline. Use pts-based calculation.
                ptsEncoderLatency = 0;
                npts videoInPts = inputFrame->GetPts();
                if (videoInPts > 0)
                {
                    ptsServerLatency = HighPrecisionClock() - videoInPts;
                }
            }
        }

        // Build VideoData JSON header
        uint32_t compressedFrameSize = static_cast<uint32_t>(frameBufSize);
        auto eViewType = frame.GetViewType();
        auto eSubframeType = (subframeCnt > 0) ? frame.GetSubframeType(0) : VideoFrame::SubframeType::UNKNOWN;
        uint64_t uiFrameNum = frame.GetSequenceNumber();
        bool discontinuity = frame.IsDiscontinuity();

        VideoData videoData(pts, originPts, ptsServerLatency, ptsEncoderLatency,
                            compressedFrameSize, eViewType, eSubframeType,
                            ptsLastSendDuration, uiFrameNum, discontinuity);

        // Allocate send buffer: JSON header + null separator + frame data
        NByteArray bufToSend;
        bufToSend.resize(videoData.GetSendSize() + 1 + frameBufSize);
        uint8_t* dataPtr = bufToSend.data();

        // Copy JSON header
        std::memcpy(dataPtr, videoData.GetSendData(), videoData.GetSendSize());
        dataPtr += videoData.GetSendSize();

        // Null separator
        *dataPtr++ = 0;

        // Copy all subframes into contiguous buffer
        frame.ConstructFrame(dataPtr);

        // Find subscriber and transmit
        Result result = Result::FAIL;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Sessions.find(session);
            if (it != m_Sessions.end())
            {
                Subscriber::Ptr pSubscriber = FindSubscriber(it->second);
                if (pSubscriber != nullptr)
                {
                    result = pSubscriber->TransmitMessage(Channel::VIDEO_OUT, bufToSend.data(), bufToSend.size());
                }
            }
        }

        return result;
    }

    // =========================================================================
    // SendAudioInit — Send audio codec init block to a client
    //
    // AMD: Same pattern as SendVideoInit but for audio channel.
    // =========================================================================

    Result ServerTransportImpl::SendAudioInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID,
                                              uint32_t channels, uint32_t layout, NAudioFormat format, uint32_t samplingRate,
                                              const void* initBlock, size_t initBlockSize)
    {
        AudioInit audioInit(initID, codec, static_cast<int32_t>(format), samplingRate, channels, layout, streamID);

        NByteArray audioExtradata;
        audioExtradata.resize(audioInit.GetSendSize() + 1 + initBlockSize);
        uint8_t* data = audioExtradata.data();

        std::memcpy(data, audioInit.GetSendData(), audioInit.GetSendSize());
        data += audioInit.GetSendSize();
        *data++ = 0;

        if (initBlock != nullptr && initBlockSize > 0)
        {
            std::memcpy(data, initBlock, initBlockSize);
        }

        Subscriber::Ptr pSubscriber;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Sessions.find(session);
            if (it != m_Sessions.end())
            {
                pSubscriber = FindSubscriber(it->second);
            }
        }

        if (pSubscriber != nullptr)
        {
            pSubscriber->SetAudioInitSentTime(HighPrecisionClock());
            pSubscriber->TransmitMessage(Channel::AUDIO_OUT, audioExtradata.data(), audioExtradata.size());

            auto* pASCallback = m_InitParams.GetAudioSenderCallback();
            if (!pSubscriber->WaitForAudioInitAck() && pASCallback != nullptr)
            {
                pASCallback->OnReadyToReceiveAudio(session, streamID, initID);
            }
        }

        return Result::OK;
    }

    // =========================================================================
    // SendAudioBuffer — Send encoded audio data to a client
    //
    // AMD: Gets buffer from TransmittableAudioBuffer, builds AudioData JSON,
    //      allocates send buffer, copies JSON + null + audio data, transmits.
    // =========================================================================

    Result ServerTransportImpl::SendAudioBuffer(SessionHandle session, StreamID streamID, const TransmittableAudioBuffer& buf)
    {
        NBufferPtr buffer;
        if (!const_cast<TransmittableAudioBuffer&>(buf).GetBuffer(&buffer) || !buffer)
        {
            return Result::FAIL;
        }

        npts pts = buf.GetPts();
        npts duration = buf.GetDuration();
        size_t bufSize = buffer->GetSize();
        int64_t sequenceNumber = buf.GetSequenceNumber();
        bool discontinuity = buf.IsDiscontinuity();

        AudioData audioData(pts, duration, static_cast<uint32_t>(bufSize), sequenceNumber, discontinuity, streamID);

        NByteArray bufToSend;
        bufToSend.resize(audioData.GetSendSize() + 1 + bufSize);
        uint8_t* dataPtr = bufToSend.data();

        std::memcpy(dataPtr, audioData.GetSendData(), audioData.GetSendSize());
        dataPtr += audioData.GetSendSize();
        *dataPtr++ = 0;
        std::memcpy(dataPtr, buffer->GetNative(), bufSize);

        Result result = Result::FAIL;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Sessions.find(session);
            if (it != m_Sessions.end())
            {
                Subscriber::Ptr pSubscriber = FindSubscriber(it->second);
                if (pSubscriber != nullptr)
                {
                    result = pSubscriber->TransmitMessage(Channel::AUDIO_OUT, bufToSend.data(), bufToSend.size());
                }
            }
        }

        return result;
    }


    // =========================================================================
    // SendControllerEvent — Broadcast input event to all subscribers
    //
    // AMD: Iterates all subscribers, calls SendEvent on each.
    // =========================================================================

    Result ServerTransportImpl::SendControllerEvent(const char* controlID, const NCtlEvent* pEvent)
    {
        Result result = Result::FAIL;
        Subscribers subscribers;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            subscribers = m_Subscribers;
        }

        for (auto& [session, subscriber] : subscribers)
        {
            result = subscriber->SendEvent(controlID, pEvent);
        }
        return result;
    }

    // =========================================================================
    // SetCursor — Send cursor bitmap to all subscribers
    //
    // AMD: Extracts bitmap dimensions, hotspot, screen size from Cursor object,
    //      builds CursorData JSON header, appends raw bitmap bytes,
    //      broadcasts to all subscribers on CURSOR channel.
    // =========================================================================

    Result ServerTransportImpl::SetCursor(const Cursor& cursor)
    {
        bool visible = false;
        bool monochrome = false;
        int width = 0;
        int height = 0;
        int pitch = 0;
        NPoint hs = {};
        NSize screenSize = {0, 0};

        // Extract bitmap info
        NSurfacePtr pCursorBitmap;
        if (const_cast<Cursor&>(cursor).GetBitmap(&pCursorBitmap) && pCursorBitmap != nullptr)
        {
            width = static_cast<int>(pCursorBitmap->size.width);
            height = static_cast<int>(pCursorBitmap->size.height);
            hs = cursor.GetHotspot();
            visible = true;
            pitch = width * 4; // Assume 4 bytes per pixel (RGBA)
            monochrome = (cursor.GetType() == Cursor::Type::MONOCHROME);
            screenSize = cursor.GetServerDisplayResolution();
        }

        // Build cursor message
        CursorData cursorData(width, height, pitch, hs.x, hs.y,
                              screenSize.width, screenSize.height, visible, monochrome);

        int bitmapSize = pitch * height;
        NByteArray buff;
        buff.resize(cursorData.GetSendSize() + 1 + bitmapSize);
        uint8_t* dataPtr = buff.data();

        std::memcpy(dataPtr, cursorData.GetSendData(), cursorData.GetSendSize());
        dataPtr += cursorData.GetSendSize();
        *dataPtr++ = 0;

        // Copy bitmap data
        if (pCursorBitmap != nullptr && bitmapSize > 0)
        {
            std::memcpy(dataPtr, pCursorBitmap->GetData(), bitmapSize);
        }

        // Broadcast to all subscribers
        TransmitMessageToAllSubscribers(Channel::CURSOR, buff.data(), buff.size());

        return Result::OK;
    }

    // =========================================================================
    // MoveCursor — Send cursor position update to all subscribers
    //
    // AMD: Builds CursorData with position only, broadcasts on CURSOR channel.
    // =========================================================================

    Result ServerTransportImpl::MoveCursor(float x, float y)
    {
        // AMD pattern: MoveCursor sends a controller event with mouse position,
        // not a separate CursorMove message class. This matches AMD's
        // ServerTransportImpl::MoveCursor which uses CtlEvent with DEVICE_MOUSE_POS.
        NCtlEvent ev = {};
        ev.value = NFloat2D{x, y};
        ev.flags = 0;  // absolute position

        // Use a well-known control ID for mouse position (matches AMD's DEVICE_MOUSE + DEVICE_MOUSE_POS)
        std::string id = "mouse_pos";
        SendControllerEvent(id.c_str(), &ev);

        return Result::OK;
    }

    // =========================================================================
    // HideCursor — Send cursor hide notification to all subscribers
    // =========================================================================

    Result ServerTransportImpl::HideCursor()
    {
        CursorData cursorData(0, 0, 0, 0, 0, 0, 0, false, false);
        TransmitMessageToAllSubscribers(Channel::CURSOR, cursorData.GetSendData(), cursorData.GetSendSize());
        return Result::OK;
    }

    // =========================================================================
    // SendApplicationMessage — Send custom app message to a specific session
    // =========================================================================

    Result ServerTransportImpl::SendApplicationMessage(SessionHandle session, const void* msg, size_t size)
    {
        Subscriber::Ptr pSubscriber;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Sessions.find(session);
            if (it != m_Sessions.end())
            {
                pSubscriber = FindSubscriber(it->second);
            }
        }

        if (pSubscriber != nullptr)
        {
            return pSubscriber->TransmitMessage(Channel::APP, msg, size);
        }
        return Result::FAIL;
    }

    // =========================================================================
    // SetSessionSecurity — Set per-session encryption passphrase
    //
    // AMD: Stores cipher passphrase per session for AES-PSK encryption.
    //      For WebRTC, DTLS-SRTP handles encryption automatically, but this
    //      can be used for additional application-layer encryption.
    // =========================================================================

    Result ServerTransportImpl::SetSessionSecurity(SessionHandle session, const char* cipherPassphrase)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (cipherPassphrase != nullptr)
        {
            auto pCipher = std::make_shared<NCipher>(cipherPassphrase);
            if (!pCipher->IsValid())
            {
                return Result::FAIL;
            }
            m_Ciphers[session] = SessionSecurityParams(pCipher);
        }
        else
        {
            m_Ciphers.erase(session);
        }
        return Result::OK;
    }

    // =========================================================================
    // Sensor Input Message Handling
    //
    // AMD: OnSensorsInMessage dispatches by SENSOR_OP_CODE:
    //      DEVICE_EVENT — parses DeviceEvent, extracts control ID + event data,
    //      calls OnControllerInputEvent callback. For HMD head pose events,
    //      extracts origin timestamp for latency tracking.
    // =========================================================================

    void ServerTransportImpl::OnSensorsInMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber)
    {
        if (pSubscriber == nullptr)
        {
            return;
        }

        switch (static_cast<SENSOR_OP_CODE>(opcode))
        {
        case SENSOR_OP_CODE::DEVICE_EVENT:
        {
            npts now = HighPrecisionClock();

            // Parse device event
            DeviceEvent data;
            data.ParseBuffer(msg, len);

            // Dispatch to input controller callback
            auto* pICCallback = m_InitParams.GetInputControllerCallback();
            if (pICCallback != nullptr)
            {
                const auto& coll = data.GetDataCollection();
                if (!coll.empty())
                {
                    const auto& dp = coll[0];
                    const char* controlID = dp.first.c_str();

                    // Extract events and dispatch
                    const auto& deData = dp.second;
                    for (size_t i = 0; i < deData.size(); i++)
                    {
                        NVariant variantValue;
                        uint64_t eventFlags = 0;
                        npts eventTimestamp = -1;
                        deData[i].FromJSON(variantValue, eventFlags, eventTimestamp);

                        NCtlEvent ctlEvent;
                        ctlEvent.value = variantValue;
                        ctlEvent.flags = eventFlags;

                        pICCallback->OnControllerInputEvent(session->GetSessionHandle(), controlID, ctlEvent);
                    }
                }
            }

            pSubscriber->OnEvent(data, len);

            // Track sensor frequency
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                if (m_LastSensorTime != 0)
                {
                    m_AverageSensorFreq += now - m_LastSensorTime;
                }
                m_LastSensorTime = now;
                m_SensorDataCount++;
            }
            break;
        }
        case SENSOR_OP_CODE::TRACKABLE_DEVICE_DISCONNECTED:
            break;
        case SENSOR_OP_CODE::TRACKABLE_DEVICE_CAPS:
            break;
        default:
            break;
        }
    }

    // =========================================================================
    // Video/Audio Out Message Handling (from client)
    //
    // AMD: OnVideoOutMessage handles INIT_ACK, FORCE_UPDATE, INIT_REQUEST.
    //      OnAudioOutMessage handles INIT_ACK, INIT_REQUEST.
    // =========================================================================

    void ServerTransportImpl::OnVideoOutMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber)
    {
        if (pSubscriber == nullptr)
        {
            return;
        }

        auto* pVSCallback = m_InitParams.GetVideoSenderCallback();

        switch (static_cast<VIDEO_OP_CODE>(opcode))
        {
        case VIDEO_OP_CODE::INIT_ACK:
        {
            VideoInitAck data;
            if (data.ParseBuffer(msg, len) && data.GetAck())
            {
                SessionHandle hSession = session->GetSessionHandle();
                pSubscriber->SetLastVideoInitAckReceived(data.GetID());

                if (pVSCallback != nullptr)
                {
                    pVSCallback->OnReadyToReceiveVideo(hSession, data.GetStreamID(), data.GetID());
                }

                // Client is ready — notify connection manager
                auto* pCMCallback = m_InitParams.GetConnectionManagerCallback();
                if (pCMCallback != nullptr)
                {
                    pCMCallback->OnClientSubscribed(hSession);
                }

                // Send START_SENSOR to legacy clients
                GenericMessage message(START_SENSOR);
                pSubscriber->TransmitMessage(Channel::SERVICE, message.GetSendData(), message.GetSendSize());
            }
            break;
        }
        case VIDEO_OP_CODE::FORCE_UPDATE:
            ForceKeyFrame(session, msg, len, pSubscriber);
            break;
        case VIDEO_OP_CODE::INIT_REQUEST:
        {
            VideoInitRequest request;
            if (request.ParseBuffer(msg, len) && pVSCallback != nullptr)
            {
                pVSCallback->OnVideoRequestInit(session->GetSessionHandle(), request.GetStreamID());
            }
            break;
        }
        default:
            break;
        }
    }

    void ServerTransportImpl::OnAudioOutMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber)
    {
        if (pSubscriber == nullptr)
        {
            return;
        }

        auto* pASCallback = m_InitParams.GetAudioSenderCallback();

        switch (static_cast<AUDIO_OP_CODE>(opcode))
        {
        case AUDIO_OP_CODE::INIT_ACK:
        {
            AudioInitAck data;
            if (data.ParseBuffer(msg, len) && data.GetAck())
            {
                pSubscriber->SetLastAudioInitAckReceived(data.GetID());
                if (pASCallback != nullptr)
                {
                    pASCallback->OnReadyToReceiveAudio(session->GetSessionHandle(), data.GetStreamID(), data.GetID());
                }
            }
            break;
        }
        case AUDIO_OP_CODE::INIT_REQUEST:
        {
            AudioInitRequest request;
            if (request.ParseBuffer(msg, len) && pASCallback != nullptr)
            {
                pASCallback->OnAudioRequestInit(session->GetSessionHandle(), request.GetStreamID());
            }
            break;
        }
        default:
            break;
        }
    }

    // =========================================================================
    // Helper Methods
    // =========================================================================

    void ServerTransportImpl::TransmitMessageToAllSubscribers(Channel channel, const void* msg, size_t msgLen)
    {
        Subscribers subscribers;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            subscribers = m_Subscribers;
        }
        for (auto& [session, subscriber] : subscribers)
        {
            subscriber->TransmitMessage(channel, msg, msgLen);
        }
    }

    Subscriber::Ptr ServerTransportImpl::FindSubscriber(Session* session) const
    {
        auto it = m_Subscribers.find(session);
        return (it != m_Subscribers.end()) ? it->second : nullptr;
    }

    bool ServerTransportImpl::DeleteSubscriber(Session* session, DisconnectReason reason)
    {
        Subscriber::Ptr pSubscriber;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Subscribers.find(session);
            if (it == m_Subscribers.end())
            {
                return false;
            }
            pSubscriber = it->second;
            m_Subscribers.erase(it);
        }

        // Notify application
        auto* pCMCallback = m_InitParams.GetConnectionManagerCallback();
        if (pCMCallback != nullptr)
        {
            pCMCallback->OnClientDisconnected(session->GetSessionHandle(), reason);
        }

        return true;
    }

    // =========================================================================
    // Session Monitor Thread
    //
    // AMD: Runs in background, checks subscriber activity timestamps,
    //      disconnects subscribers that have been idle longer than timeout.
    // =========================================================================

    void ServerTransportImpl::SessionMonitorLoop()
    {
        while (m_SessionMonitorRunning)
        {
            std::this_thread::sleep_for(std::chrono::seconds(1));

            if (!m_SessionMonitorRunning)
            {
                break;
            }

            npts now = HighPrecisionClock();
            npts timeoutThreshold = SUBSCRIBER_CONNECTION_TIMEOUT * 10000000LL; // seconds to 100ns units

            std::vector<Session*> timedOut;
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                for (auto& [session, subscriber] : m_Subscribers)
                {
                    npts lastActivity = subscriber->GetLastActivityTime();
                    if (lastActivity > 0 && (now - lastActivity) > timeoutThreshold)
                    {
                        timedOut.push_back(session);
                    }
                }
            }

            // Disconnect timed-out sessions outside the lock
            for (Session* session : timedOut)
            {
                DeleteSubscriber(session, DisconnectReason::TIMEOUT);
            }
        }
    }

    // =========================================================================
    // High-precision clock utility
    // =========================================================================

    npts ServerTransportImpl::HighPrecisionClock()
    {
        auto now = std::chrono::high_resolution_clock::now();
        auto ns  = std::chrono::duration_cast<std::chrono::nanoseconds>(
                       now.time_since_epoch()).count();
        return static_cast<npts>(ns / 100);  // 100-nanosecond units (matches NHighPrecisionClock)
    }

    // =========================================================================
    // Decrypt — AES-256-GCM authenticated decryption via NCipher
    //
    // AMD: Decrypts incoming message using per-session cipher. If no cipher
    //      is set or cipher is invalid, passes message through unencrypted.
    //      On authentication failure, drops the message (tampered data).
    // =========================================================================

    bool ServerTransportImpl::Decrypt(Session* session, Channel channel, int msgID,
                                      const void* message, size_t messageSize, Subscriber::Ptr pSubscriber)
    {
        std::shared_ptr<NCipher> pCipher;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            auto it = m_Ciphers.find(session->GetSessionHandle());
            if (it == m_Ciphers.end()) return false;
            pCipher = it->second.GetCipher();
        }

        if (pCipher == nullptr || !pCipher->IsValid())
        {
            ProcessMessage(session, channel, msgID, message, messageSize, pSubscriber);
            return true;
        }

        // AES-256-GCM authenticated decryption via Mbed TLS
        size_t clearTextBufSize = pCipher->GetClearTextBufferSize(messageSize);
        if (clearTextBufSize == 0)
        {
            return false;
        }

        NByteArray clearText(clearTextBufSize);
        size_t clearTextOfs = 0;
        size_t clearTextSize = 0;

        npts decryptStart = HighPrecisionClock();

        bool ok = pCipher->Decrypt(message, messageSize,
                                   clearText.data(), &clearTextOfs, &clearTextSize);

        npts decryptDuration = HighPrecisionClock() - decryptStart;

        if (!ok)
        {
            // Authentication failed — data tampered or wrong key
            return false;
        }

        // Track decryption time for QoS stats
        if (pSubscriber != nullptr)
        {
            pSubscriber->AddDecryptionTime(decryptDuration);
        }

        ProcessMessage(session, channel, msgID,
                       clearText.data() + clearTextOfs, clearTextSize, pSubscriber);
        return true;
    }

    // =========================================================================
    // CleanupExpiredSessionIDs — Remove stale cipher entries
    //
    // AMD: Iterates m_Ciphers, removes entries older than
    //      SUBSCRIBER_CONNECTION_TIMEOUT using SessionSecurityParams creation time.
    // =========================================================================

    void ServerTransportImpl::CleanupExpiredSessionIDs()
    {
        time_t now = time(nullptr);
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (auto it = m_Ciphers.begin(); it != m_Ciphers.end(); )
        {
            if (now - it->second.GetCreationTime() > SUBSCRIBER_CONNECTION_TIMEOUT)
            {
                it = m_Ciphers.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    // =========================================================================
    // Discovery callbacks
    //
    // AMD: OnDiscoveryRequest and OnConnectionRequest delegate to
    //      ConnectionManagerCallback. OnConnectionRequest creates a new
    //      subscriber and adds it to the subscriber map.
    // =========================================================================

    ServerTransport::ConnectionManagerCallback::ClientAction
    ServerTransportImpl::OnDiscoveryRequest(const char* clientID)
    {
        auto* pCMCallback = m_InitParams.GetConnectionManagerCallback();
        if (pCMCallback != nullptr)
        {
            return pCMCallback->OnDiscoveryRequest(clientID);
        }
        return ServerTransport::ConnectionManagerCallback::ClientAction::ACCEPT;
    }

    ServerTransport::ConnectionManagerCallback::ClientAction
    ServerTransportImpl::OnConnectionRequest(Session* session, const char* clientID,
                                             ServerTransport::ConnectionManagerCallback::ClientRole role)
    {
        auto* pCMCallback = m_InitParams.GetConnectionManagerCallback();
        if (pCMCallback == nullptr)
        {
            return ServerTransport::ConnectionManagerCallback::ClientAction::REFUSE;
        }

        SessionHandle hSession = session->GetSessionHandle();
        auto action = pCMCallback->OnConnectionRequest(hSession, clientID, role);

        if (action == ServerTransport::ConnectionManagerCallback::ClientAction::ACCEPT)
        {
            // Create subscriber for this session
            Session::Ptr sessionPtr(session, [](Session*){});  // non-owning shared_ptr
            auto pSubscriber = std::make_shared<Subscriber>(sessionPtr);
            pSubscriber->SetID(clientID);
            pSubscriber->SetRole(role);

            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_Subscribers[session] = pSubscriber;
            m_Sessions[hSession] = session;
        }

        return action;
    }

    // =========================================================================
    // ReceiverCallback implementations
    // =========================================================================

    void ServerTransportImpl::OnMessageReceived(Session* session, Channel channel, int msgID,
                                                 const void* message, size_t messageSize)
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (!m_Initialized || m_Stop)
            {
                fprintf(stderr, "[ServerTransport] OnMessageReceived: DROPPED (not initialized or stopped)\n");
                fflush(stderr);
                return;
            }
        }

        uint8_t opcode = (message && messageSize > 0) ? *(static_cast<const uint8_t*>(message)) : 0xFF;
        fprintf(stderr, "[ServerTransport] OnMessageReceived: channel=%d opcode=0x%02X size=%zu session=%p\n",
            static_cast<int>(channel), opcode, messageSize, static_cast<void*>(session));
        fflush(stderr);

        Subscriber::Ptr pSubscriber = FindSubscriber(session);
        fprintf(stderr, "[ServerTransport] OnMessageReceived: subscriber=%s\n",
            pSubscriber ? "FOUND" : "NULL");
        fflush(stderr);

        // Try decryption first if cipher is available
        if (pSubscriber != nullptr)
        {
            std::shared_ptr<NCipher> pCipher;
            pSubscriber->GetCipher(&pCipher);
            if (pCipher != nullptr && pCipher->IsValid())
            {
                Decrypt(session, channel, msgID, message, messageSize, pSubscriber);
                return;
            }
        }

        ProcessMessage(session, channel, msgID, message, messageSize, pSubscriber);
    }

    void ServerTransportImpl::OnTerminate(Session* session, ReceiverCallback::TerminationReason reason)
    {
        using DR = ServerTransport::ConnectionManagerCallback::DisconnectReason;
        DR disconnectReason = DR::CLIENT_DISCONNECTED;
        switch (reason)
        {
        case ReceiverCallback::TerminationReason::DISCONNECT:
            disconnectReason = DR::CLIENT_DISCONNECTED;
            break;
        case ReceiverCallback::TerminationReason::TIMEOUT:
            disconnectReason = DR::TIMEOUT;
            break;
        }
        DeleteSubscriber(session, disconnectReason);
    }

    // =========================================================================
    // ProcessMessage — dispatch by channel
    // =========================================================================

    void ServerTransportImpl::ProcessMessage(Session* session, Channel channel, int msgID,
                                              const void* message, size_t messageSize, Subscriber::Ptr pSubscriber)
    {
        (void)msgID;
        npts now = NHighPrecisionClock();

        if (pSubscriber != nullptr)
        {
            pSubscriber->SetLastActivityTime(now);
        }

        uint8_t opcode = *(static_cast<const uint8_t*>(message));

        switch (channel)
        {
        case Channel::SERVICE:
            OnServiceMessage(session, opcode, message, messageSize, pSubscriber);
            break;
        case Channel::SENSORS_IN:
        case Channel::CONTROLLER_IN:
            OnSensorsInMessage(session, opcode, message, messageSize, pSubscriber);
            break;
        case Channel::VIDEO_OUT:
            OnVideoOutMessage(session, opcode, message, messageSize, pSubscriber);
            break;
        case Channel::AUDIO_OUT:
            OnAudioOutMessage(session, opcode, message, messageSize, pSubscriber);
            break;
        case Channel::AUDIO_IN:
            if (pSubscriber != nullptr)
            {
                auto* pARCallback = m_InitParams.GetAudioReceiverCallback();
                pSubscriber->OnAudioInMessage(opcode, message, messageSize,
                                               session->GetSessionHandle(), pARCallback);
            }
            break;
        case Channel::USER_DEFINED:
            if (pSubscriber != nullptr)
            {
                pSubscriber->OnUserDefinedMessage(message, messageSize);
                auto* pAppCallback = m_InitParams.GetAppCallback();
                if (pAppCallback != nullptr)
                {
                    pAppCallback->OnAppMessage(session->GetSessionHandle(), message, messageSize);
                }
            }
            break;
        default:
            break;
        }
    }

    // =========================================================================
    // NewClientSessionCreated — set up cipher for new session
    // =========================================================================

    void ServerTransportImpl::NewClientSessionCreated(Session* session) noexcept
    {
        const std::string sPassphrase = m_InitParams.GetPassphrase();
        if (!sPassphrase.empty())
        {
            auto pCipher = std::make_shared<NCipher>(sPassphrase.c_str());
            SessionHandle hSession = session->GetSessionHandle();
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_Ciphers[hSession] = SessionSecurityParams(pCipher);
        }
    }

    // =========================================================================
    // CreateSubscriber / AddSubscriber
    // =========================================================================

    bool ServerTransportImpl::CreateSubscriber(Session* session)
    {
        Session::Ptr sessionPtr(session, [](Session*){});  // non-owning shared_ptr
        auto pSubscriber = std::make_shared<Subscriber>(sessionPtr);
        return AddSubscriber(session, pSubscriber);
    }

    bool ServerTransportImpl::AddSubscriber(Session* session, Subscriber::Ptr pSubscriber)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto it = m_Subscribers.find(session);
        if (it != m_Subscribers.end())
        {
            return false; // Already exists
        }
        m_Subscribers[session] = pSubscriber;
        m_Sessions[session->GetSessionHandle()] = session;
        // AMD: session->RegisterReceiverCallback(this) — register to receive client messages
        session->RegisterReceiverCallback(this);
        return true;
    }

    // =========================================================================
    // FindCipherForSession
    // =========================================================================

    std::shared_ptr<NCipher> ServerTransportImpl::FindCipherForSession(SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto it = m_Ciphers.find(session);
        if (it != m_Ciphers.end())
        {
            return it->second.GetCipher();
        }
        return nullptr;
    }

    // =========================================================================
    // StopStreaming
    // =========================================================================

    void ServerTransportImpl::StopStreaming()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Stop = true;
    }

    // =========================================================================
    // OnFillOptionsCallback / OnClientConnectCallback implementations
    // =========================================================================

    transport_common::Result ServerTransportImpl::OnFillOptions(bool /*discovery*/, Session* /*session*/, void* /*options*/)
    {
        // Options are filled by the application via the callback chain.
        // Default implementation does nothing.
        return transport_common::Result::OK;
    }

    transport_common::Result ServerTransportImpl::OnDiscovery(Session* /*session*/)
    {
        return transport_common::Result::OK;
    }

    transport_common::Result ServerTransportImpl::OnClientConnected(Session* session)
    {
        if (session != nullptr)
        {
            CreateSubscriber(session);
        }
        return transport_common::Result::OK;
    }

    bool ServerTransportImpl::AuthorizeDiscoveryRequest(Session* /*session*/, const char* deviceID)
    {
        auto* pCMCallback = m_InitParams.GetConnectionManagerCallback();
        if (pCMCallback != nullptr)
        {
            auto action = pCMCallback->OnDiscoveryRequest(deviceID);
            return action == ServerTransport::ConnectionManagerCallback::ClientAction::ACCEPT;
        }
        return true;
    }

    bool ServerTransportImpl::AuthorizeConnectionRequest(Session* session, const char* deviceID)
    {
        auto* pCMCallback = m_InitParams.GetConnectionManagerCallback();
        if (pCMCallback != nullptr)
        {
            // AMD: AuthorizeConnectionRequest calls OnConnectionRequest (not OnDiscoveryRequest)
            // OnConnectionRequest adds the session to m_activeSessions and returns ACCEPT/REFUSE
            SessionHandle hSession = (session != nullptr) ? session->GetSessionHandle() : INVALID_SESSION_HANDLE;
            auto action = pCMCallback->OnConnectionRequest(
                hSession, deviceID,
                ServerTransport::ConnectionManagerCallback::ClientRole::CONTROLLER);
            return action == ServerTransport::ConnectionManagerCallback::ClientAction::ACCEPT;
        }
        return true;
    }

} // namespace nsdk::transport_nimbus
