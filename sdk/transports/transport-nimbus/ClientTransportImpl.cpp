/*
 * NimbusStream SDK — Client Transport Implementation
 * File #015 — Section 2: transport-nimbus
 * AMD ref: transport-amd/ClientTransportImpl.cpp (1195 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Client-side transport: server discovery, connection, stream subscription,
 * sending input/audio/video, receiving video/audio/cursor/stats,
 * encryption (OpenSSL AES-256-GCM), turnaround latency, frame loss + IDR recovery.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ClientTransportImpl.h"
#include "ClientSessionImpl.h"
#include "ClientImpl.h"
#include "Misc.h"
#include "Channels.h"
#include "NLog.h"

#include "messages/audio/AudioInit.h"
#include "messages/audio/AudioData.h"
#include "messages/sensors/DeviceEvent.h"
#include "messages/service/StartStop.h"
#include "messages/service/Stats.h"
#include "messages/video/Cursor.h"
#include "messages/video/VideoInit.h"
#include "messages/video/VideoData.h"
#include "messages/sensors/TrackableDeviceCaps.h"

#include "util/encryption/NCipher.h"

#include <chrono>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <thread>
#include <cassert>

// ─────────────────────────────────────────────────────────────────────────────
// Utilities
// ─────────────────────────────────────────────────────────────────────────────

namespace
{
    static constexpr const char* LOG_TAG = "ClientTransportImpl";
    static constexpr int DISCOVERY_TIMEOUT_SEC = 3;
    static constexpr nsdk::npts NSDK_SECOND = 10000000LL; // 1s in 100ns ticks

    // High-precision clock returning 100-nanosecond ticks (matches AMD npts)
    inline nsdk::npts HighPrecisionClock()
    {
        auto now = std::chrono::high_resolution_clock::now();
        auto ns  = std::chrono::duration_cast<std::chrono::nanoseconds>(
                       now.time_since_epoch()).count();
        return static_cast<nsdk::npts>(ns / 100);
    }

    inline void SleepMs(uint32_t ms)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
}



#define NSDK_RETURN_IF_FALSE(expr, retval, ...) \
    do { if (!(expr)) { NLog::Error(LOG_TAG, __VA_ARGS__); return retval; } } while(0)


// ─────────────────────────────────────────────────────────────────────────────
// Server stat property keys
// ─────────────────────────────────────────────────────────────────────────────

namespace nsdk::transport_nimbus
{
    static constexpr const char* STAT_SERVER_GPU_CLK   = "ServerGpuClk";
    static constexpr const char* STAT_SERVER_GPU_USAGE = "ServerGpuUsage";
    static constexpr const char* STAT_SERVER_GPU_TEMP  = "ServerGpuTemp";
    static constexpr const char* STAT_SERVER_CPU_CLK   = "ServerCpuClk";
    static constexpr const char* STAT_SERVER_CPU_TEMP  = "ServerCpuTemp";
    static constexpr const char* ID_SESSION_ID         = "NSDK_SessionID";

    // ─────────────────────────────────────────────────────────────────────────
    // TurnaroundLatencyThread — sends periodic empty pose messages to measure
    // round-trip latency between client and server (AMD: TurnaroundLatencyThread)
    // ─────────────────────────────────────────────────────────────────────────

    void ClientTransportImpl::TurnaroundLatencyThreadFunc()
    {
        NLog::Info(LOG_TAG, "TurnaroundLatencyThread started");

        while (m_LatencyThreadRunning.load())
        {
            npts lastPts;
            uint32_t period;
            {
                std::lock_guard<std::recursive_mutex> lock(m_LatencyGuard);
                lastPts = m_LatencyLastPts;
                period  = m_LatencyPeriodMs;
            }

            // Wait until period has elapsed since last pose message
            npts elapsedMs = static_cast<npts>(
                (HighPrecisionClock() - lastPts) / 10000);
            while (elapsedMs < period && m_LatencyThreadRunning.load())
            {
                SleepMs(1);
                {
                    std::lock_guard<std::recursive_mutex> lock(m_LatencyGuard);
                    lastPts = m_LatencyLastPts;
                    period  = m_LatencyPeriodMs;
                }
                elapsedMs = static_cast<npts>(
                    (HighPrecisionClock() - lastPts) / 10000);
            }

            if (!m_LatencyThreadRunning.load())
                break;

            // Send an empty pose message with current timestamp
            npts pts = HighPrecisionClock();

            DeviceEvent deviceEvent(m_LatencyStreamID);
            // Add empty head pose for latency measurement
            NCtlEvent emptyPose{};
            emptyPose.value = static_cast<int64_t>(0);
            emptyPose.flags = 0;
            std::string hmdPoseID = "hmd_head_pose";
            deviceEvent.AddValue(hmdPoseID, emptyPose.value, emptyPose.flags, pts);
            deviceEvent.Prepare();

            {
                std::lock_guard<std::recursive_mutex> lock(m_LatencyGuard);
                m_LatencyLastPts = pts;
            }

            SendMsg(Channel::SENSORS_IN, deviceEvent.GetSendData(),
                    deviceEvent.GetSendSize());
        }

        NLog::Info(LOG_TAG, "TurnaroundLatencyThread terminated");
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Destructor
    // ─────────────────────────────────────────────────────────────────────────

    ClientTransportImpl::~ClientTransportImpl()
    {
        // Stop latency thread
        m_LatencyThreadRunning.store(false);
        if (m_TurnaroundLatencyThread.joinable())
        {
            m_TurnaroundLatencyThread.join();
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Start / Shutdown
    // ─────────────────────────────────────────────────────────────────────────

    Result ClientTransportImpl::Start(const ClientInitParameters& params)
    {
        Result result = Result::FAIL;

        if (m_pClient != nullptr)
        {
            Shutdown();
        }

        NLog::Info(LOG_TAG, "Start()");

        std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
        // static_cast: libwebrtc requires -fno-rtti, so dynamic_cast is unavailable.
        // The caller is responsible for passing the correct type.
        m_clientInitParameters =
            static_cast<const ClientInitParametersNimbus&>(params);

        std::string cipherPassphrase = m_clientInitParameters.GetPassphrase();

        m_pClient = std::make_shared<ClientImpl>();
        m_pClient->SetDatagramSize(m_clientInitParameters.GetDatagramSize());

        if (!cipherPassphrase.empty())
        {
            m_pCipher = std::make_shared<NCipher>(cipherPassphrase.c_str());
        }
        else
        {
            m_pCipher = nullptr;
        }

        result = Result::OK;
        return result;
    }

    Result ClientTransportImpl::Shutdown()
    {
        Result result = Result::OK;

        NLog::Info(LOG_TAG, "Shutdown()");

        result = Disconnect();

        std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
        m_pClient  = nullptr;
        m_pCipher  = nullptr;

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Server Discovery
    // ─────────────────────────────────────────────────────────────────────────

    Result ClientTransportImpl::FindServers()
    {
        std::shared_ptr<ClientImpl> pClient;
        {
            std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
            pClient = m_pClient;
        }
        NSDK_RETURN_IF_FALSE(pClient != nullptr, Result::FAIL,
                             "FindServers() Client object missing");

        Result result = Result::FAIL;
        NLog::Info(LOG_TAG, "FindServers()");

        uint16_t port = m_clientInitParameters.GetDiscoveryPort();
        std::string strID = m_clientInitParameters.GetID();
        const char* ID = strID.empty() ? nullptr : strID.c_str();
        size_t count = 0;
        ServerEnumCallback* serverEnumCB =
            m_clientInitParameters.GetServerEnumCallback();

        result = pClient->EnumerateServers(
            ID, port, DISCOVERY_TIMEOUT_SEC, &count, serverEnumCB);

        NLog::Info(LOG_TAG, result == Result::OK
            ? "FindServers() Servers enumerated successfully"
            : "FindServers() Enumerating servers failed");

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Connect / Disconnect
    // ─────────────────────────────────────────────────────────────────────────

    Result ClientTransportImpl::Connect(const char* url)
    {
        std::shared_ptr<ClientImpl> pClient;
        std::shared_ptr<NCipher> pCipher;
        {
            std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
            pClient = m_pClient;
            pCipher = m_pCipher;
        }
        NSDK_RETURN_IF_FALSE(pClient != nullptr, Result::FAIL,
                             "Connect() Client object missing");

        Result result = Result::FAIL;
        NLog::Info(LOG_TAG, "Connect()");

        std::lock_guard<std::recursive_mutex> sessionLock(m_SessionGuard);

        ServerParameters* serverParameters = nullptr;
        std::string strID = m_clientInitParameters.GetID();
        const char* ID = strID.empty() ? nullptr : strID.c_str();

        // AMD pattern: (Session**)&m_pSession — works because m_pSession is Session*
        result = pClient->ConnectToServerAndQueryParameters(
            url, ID,
            &m_pSession,
            &serverParameters);

        fprintf(stderr, "[ClientTransport] ConnectToServerAndQueryParameters returned result=%d session=%p params=%p\n",
            static_cast<int>(result), (void*)m_pSession, (void*)serverParameters);
        fflush(stderr);

        // Notify connection manager callback
        if (m_clientInitParameters.GetConnectionManagerCallback() != nullptr)
        {
            if (result == Result::OK)
            {
                ServerDescriptorNimbus desc(
                    serverParameters->GetName(),
                    serverParameters->GetUrl(),
                    "NimbusStream server");
                m_clientInitParameters.GetConnectionManagerCallback()
                    ->OnConnectionEstablished(desc);
            }
            else if (result == Result::CONNECTION_TIMEOUT)
            {
                m_clientInitParameters.GetConnectionManagerCallback()
                    ->OnConnectionTerminated(
                        ConnectionManagerCallback::TerminationReason::TIMEOUT);
            }
        }

        if (result != Result::OK)
        {
            NLog::Error(LOG_TAG,
                "Connect() ConnectToServerAndQueryParameters failed");
        }
        else if (m_pSession == nullptr)
        {
            NLog::Error(LOG_TAG, "Connect() Session object missing");
            result = Result::FAIL;
        }
        else if (serverParameters == nullptr)
        {
            NLog::Error(LOG_TAG, "Connect() Server parameters missing");
            result = Result::FAIL;
        }
        else
        {
            NLog::Info(LOG_TAG, "Connect() succeeded");
            m_pSession->RegisterReceiverCallback(this);

            fprintf(stderr, "[ClientTransport] About to call Activate()\n");
            fflush(stderr);

            result = pClient->Activate();

            fprintf(stderr, "[ClientTransport] Activate() returned result=%d\n", static_cast<int>(result));
            fflush(stderr);

            if (result != Result::OK)
            {
                NLog::Error(LOG_TAG, "Client failed to activate");
            }
            else
            {
                NLog::Info(LOG_TAG, "Connect() Client (re)activated");
            }
        }

        return result;
    }

    Result ClientTransportImpl::Disconnect()
    {
        Result result = Result::OK;

        NLog::Info(LOG_TAG, "Disconnect()");

        // Stop latency thread
        m_LatencyThreadRunning.store(false);
        if (m_TurnaroundLatencyThread.joinable())
        {
            m_TurnaroundLatencyThread.join();
        }

        // Notify connection manager
        if (m_clientInitParameters.GetConnectionManagerCallback() != nullptr)
        {
            m_clientInitParameters.GetConnectionManagerCallback()
                ->OnConnectionTerminated(
                    ConnectionManagerCallback::TerminationReason::CLOSED_BY_CLIENT);
        }

        // Unsubscribe from all video streams
        for (auto& streamID : m_SubscribedVideoStreams)
        {
            StopRequest stopReq(streamID, INVALID_STREAM);
            Result r = SendMsg(Channel::SERVICE,
                               stopReq.GetSendData(), stopReq.GetSendSize());
            if (r != Result::OK)
            {
                NLog::Error(LOG_TAG,
                    "Disconnect() Failed to send video Stop Request");
            }
        }
        m_SubscribedVideoStreams.clear();

        // Unsubscribe from all audio streams
        for (auto& streamID : m_SubscribedAudioStreams)
        {
            StopRequest stopReq(INVALID_STREAM, streamID);
            Result r = SendMsg(Channel::SERVICE,
                               stopReq.GetSendData(), stopReq.GetSendSize());
            if (r != Result::OK)
            {
                NLog::Error(LOG_TAG,
                    "Disconnect() Failed to send audio Stop Request");
            }
        }
        m_SubscribedAudioStreams.clear();
        m_FrameLossInfoMap.clear();

        // Terminate session
        Session* session = nullptr;
        {
            std::lock_guard<std::recursive_mutex> lock(m_SessionGuard);
            session = m_pSession;
            m_pSession = nullptr;
        }
        if (session != nullptr)
        {
            session->Terminate();
        }

        // Deactivate client
        std::shared_ptr<ClientImpl> pClient;
        {
            std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
            pClient = m_pClient;
        }
        if (pClient != nullptr)
        {
            pClient->Deactivate();
        }

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Stream Subscription
    // ─────────────────────────────────────────────────────────────────────────

    Result ClientTransportImpl::SubscribeToVideoStream(StreamID streamID)
    {
        fprintf(stderr, "[ClientTransport] SubscribeToVideoStream() called, streamID=%lld\n", (long long)streamID);
        fflush(stderr);
        Result result = Result::FAIL;

        StartRequest startRequest(
            m_clientInitParameters.GetDisplayModel(),
            m_clientInitParameters.GetDisplayWidth(),
            m_clientInitParameters.GetDisplayHeight(),
            m_clientInitParameters.GetFramerate(),
            static_cast<int64_t>(m_clientInitParameters.GetBitrate()),
            0, // interpupillary distance
            0, // aspect ratio
            0, // separate eye processing
            0, // video codec
            0, // nonlinear scaling
            0, // audio codec
            0, // audio channels
            0, // audio channel layout
            m_clientInitParameters.GetDisplayClientWidth(),
            m_clientInitParameters.GetDisplayClientHeight(),
            streamID, INVALID_STREAM
        );

        result = SendMsg(Channel::SERVICE,
                         startRequest.GetSendData(),
                         startRequest.GetSendSize());

        if (result != Result::OK)
        {
            NLog::Error(LOG_TAG,
                "SubscribeToVideoStream() Failed to send Start Request");
        }
        else
        {
            NLog::Info(LOG_TAG, "SubscribeToVideoStream() sent Start Request");
            m_SubscribedVideoStreams.insert(streamID);

            // Start turnaround latency thread
            uint32_t latencyPeriod =
                m_clientInitParameters.GetLatencyMessagePeriod();
            float framerate = m_clientInitParameters.GetFramerate();
            if (latencyPeriod == 0)
            {
                latencyPeriod = framerate > 0
                    ? static_cast<uint32_t>(std::round(1000.0f / framerate))
                    : TURNAROUND_LATENCY_MESSAGE_PERIOD;
            }

            {
                std::lock_guard<std::recursive_mutex> lock(m_LatencyGuard);
                m_LatencyLastPts   = HighPrecisionClock();
                m_LatencyPeriodMs  = latencyPeriod;
                m_LatencyStreamID  = streamID;
            }

            m_LatencyThreadRunning.store(true);
            m_TurnaroundLatencyThread = std::thread(
                &ClientTransportImpl::TurnaroundLatencyThreadFunc, this);
        }

        return result;
    }

    Result ClientTransportImpl::SubscribeToAudioStream(StreamID streamID)
    {
        fprintf(stderr, "[ClientTransport] SubscribeToAudioStream() called, streamID=%lld\n", (long long)streamID);
        fflush(stderr);
        Result result = Result::FAIL;

        StartRequest startRequest(
            m_clientInitParameters.GetDisplayModel(),
            m_clientInitParameters.GetDisplayWidth(),
            m_clientInitParameters.GetDisplayHeight(),
            m_clientInitParameters.GetFramerate(),
            static_cast<int64_t>(m_clientInitParameters.GetBitrate()),
            0, 0, 0, 0, 0, 0, 0, 0,
            m_clientInitParameters.GetDisplayClientWidth(),
            m_clientInitParameters.GetDisplayClientHeight(),
            INVALID_STREAM, streamID
        );

        result = SendMsg(Channel::SERVICE,
                         startRequest.GetSendData(),
                         startRequest.GetSendSize());

        if (result != Result::OK)
        {
            NLog::Error(LOG_TAG,
                "SubscribeToAudioStream() Failed to send Start Request");
        }
        else
        {
            m_SubscribedAudioStreams.insert(streamID);
            NLog::Info(LOG_TAG, "SubscribeToAudioStream() sent Start Request");
        }

        return result;
    }

    Result ClientTransportImpl::UnsubscribeFromVideoStream(StreamID streamID)
    {
        Result result = Result::FAIL;
        StopRequest stop(streamID, INVALID_STREAM);
        result = SendMsg(Channel::SERVICE,
                         stop.GetSendData(), stop.GetSendSize());
        if (result != Result::OK)
        {
            NLog::Error(LOG_TAG,
                "UnsubscribeFromVideoStream() Failed to send Stop Request");
        }
        else
        {
            m_SubscribedVideoStreams.erase(streamID);
            m_FrameLossInfoMap.erase(streamID);
            NLog::Info(LOG_TAG,
                "UnsubscribeFromVideoStream() sent Stop Request");
        }
        return result;
    }

    Result ClientTransportImpl::UnsubscribeFromAudioStream(StreamID streamID)
    {
        Result result = Result::FAIL;
        StopRequest stop(INVALID_STREAM, streamID);
        result = SendMsg(Channel::SERVICE,
                         stop.GetSendData(), stop.GetSendSize());
        if (result != Result::OK)
        {
            NLog::Error(LOG_TAG,
                "UnsubscribeFromAudioStream() Failed to send Stop Request");
        }
        else
        {
            m_SubscribedAudioStreams.erase(streamID);
            NLog::Info(LOG_TAG,
                "UnsubscribeFromAudioStream() sent Stop Request");
        }
        return result;
    }


    // ─────────────────────────────────────────────────────────────────────────
    // Send Video / Audio / Controllers / Devices / Stats / App Messages
    // ─────────────────────────────────────────────────────────────────────────

    Result ClientTransportImpl::SendVideoInit(
        const char* codec, StreamID streamID, InitID initID,
        const NSize& streamResolution, const NRect& viewport,
        uint32_t bitDepth, const void* initBlock, size_t initBlockSize)
    {
        VideoInit videoInit(initID, codec,
                            streamResolution.width, streamResolution.height,
                            viewport, false, bitDepth, streamID);
        return SendMessageWithData(Channel::VIDEO_IN, &videoInit,
                                   initBlock, initBlockSize);
    }

    Result ClientTransportImpl::SendVideoFrame(
        StreamID streamID,
        const TransmittableVideoFrame& frame)
    {
        Result result = Result::FAIL;

        // Calculate total frame buffer size from all subframes
        size_t frameBufSize = frame.CalculateRequiredBufferSize();
        if (frameBufSize == 0)
        {
            return Result::INVALID_ARG;
        }

        // Extract timing info
        npts pts = frame.GetPts();
        npts originPts = frame.GetOriginPts();
        size_t subframeCnt = frame.GetSubframeCount();
        auto eViewType = frame.GetViewType();
        auto eSubframeType = (subframeCnt > 0)
            ? frame.GetSubframeType(0)
            : transport_common::VideoFrame::SubframeType::UNKNOWN;
        uint64_t frameNum = frame.GetSequenceNumber();
        bool discontinuity = frame.IsDiscontinuity();

        // Build VideoData JSON header (client→server direction)
        VideoData videoData(pts, originPts, 0, 0,
                            static_cast<uint32_t>(frameBufSize),
                            eViewType, eSubframeType,
                            0, frameNum, discontinuity,
                            streamID);

        // Allocate send buffer: JSON header + null separator + frame data
        size_t totalSize = videoData.GetSendSize() + 1 + frameBufSize;
        SendData buffer = SendData(new char[totalSize]);
        char* rawPtr = buffer.get();

        std::memcpy(rawPtr, videoData.GetSendData(), videoData.GetSendSize());
        rawPtr += videoData.GetSendSize();
        *rawPtr++ = 0; // null separator

        // Copy all subframes into contiguous buffer
        frame.ConstructFrame(reinterpret_cast<uint8_t*>(rawPtr));

        result = SendMsg(Channel::VIDEO_IN, buffer.get(), totalSize);

        return result;
    }

    Result ClientTransportImpl::SendAudioInit(
        const char* codec, StreamID streamID, InitID initID,
        NAudioFormat format, uint32_t channels, uint32_t layout,
        uint32_t samplingRate, const void* initBlock, size_t initBlockSize)
    {
        AudioInit audioInit(initID, codec, static_cast<int32_t>(format), samplingRate,
                            channels, layout, streamID);
        return SendMessageWithData(Channel::AUDIO_IN, &audioInit,
                                   initBlock, initBlockSize);
    }

    Result ClientTransportImpl::SendAudioBuffer(
        StreamID streamID,
        const TransmittableAudioBuffer& transmittableBuf)
    {
        Result result = Result::FAIL;

        NBufferPtr buf;
        if (!const_cast<TransmittableAudioBuffer&>(transmittableBuf).GetBuffer(&buf) || buf == nullptr)
        {
            result = Result::INVALID_ARG;
        }
        else
        {
            npts pts      = buf->GetPts();
            npts duration = buf->GetDuration();
            uint32_t size = static_cast<uint32_t>(buf->GetSize());

            AudioData audioData(pts, duration, size,
                                transmittableBuf.GetSequenceNumber(),
                                transmittableBuf.IsDiscontinuity(),
                                streamID);

            result = SendMessageWithData(Channel::AUDIO_IN, &audioData,
                                         buf->GetNative(), buf->GetSize());
        }

        return result;
    }

    Result ClientTransportImpl::SendControllerEvent(
        const char* controlID, const NCtlEvent& event)
    {
        DeviceEvent devEvent;
        devEvent.AddValue(controlID, event.value, event.flags,
                          HighPrecisionClock());
        devEvent.Prepare();

        return SendMsg(Channel::SENSORS_IN,
                       devEvent.GetSendData(), devEvent.GetSendSize());
    }

    Result ClientTransportImpl::SendTrackableDevicePose(
        const char* deviceID, const Pose& pose)
    {
        if (deviceID == nullptr)
        {
            return Result::INVALID_ARG;
        }

        // Build DeviceEvent with pose data and current timestamp
        DeviceEvent devEvent;
        npts now = HighPrecisionClock();

        // Pack pose components as individual values with timestamp
        std::string poseID = std::string(deviceID) + "_pose";
        devEvent.AddPoseValue(poseID, pose, now);
        devEvent.Prepare();

        return SendMsg(Channel::SENSORS_IN,
                       devEvent.GetSendData(), devEvent.GetSendSize());
    }

    Result ClientTransportImpl::SendDeviceConnected(
        const char* deviceID, NCtlDeviceType eType, const char* description)
    {
        Result result = Result::FAIL;

        TrackableDeviceCaps::DeviceClass eClass =
            TrackableDeviceCaps::DeviceClass::UNKNOWN;

        switch (eType)
        {
        case NCtlDeviceType::UNKNOWN:
            eClass = TrackableDeviceCaps::DeviceClass::UNKNOWN;       break;
        case NCtlDeviceType::DISPLAY:
            eClass = TrackableDeviceCaps::DeviceClass::HMD;           break;
        case NCtlDeviceType::VR_CONTROLLER:
            eClass = TrackableDeviceCaps::DeviceClass::VR_CONTROLLER; break;
        case NCtlDeviceType::MOUSE:
            eClass = TrackableDeviceCaps::DeviceClass::MOUSE;         break;
        case NCtlDeviceType::TOUCHSCREEN:
            eClass = TrackableDeviceCaps::DeviceClass::TOUCHSCREEN;   break;
        case NCtlDeviceType::KEYBOARD:
            eClass = TrackableDeviceCaps::DeviceClass::KEYBOARD;      break;
        case NCtlDeviceType::GAME_CONTROLLER:
            eClass = TrackableDeviceCaps::DeviceClass::GAME_CONTROLLER; break;
        }

        TrackableDeviceCaps caps(
            std::string(deviceID), eClass, description,
            nullptr, nullptr, false);

        result = SendMsg(Channel::SERVICE,
                         caps.GetSendData(), caps.GetSendSize());

        return result;
    }

    Result ClientTransportImpl::SendDeviceDisconnected(
        const char* deviceID)
    {
        if (deviceID == nullptr)
        {
            return Result::INVALID_ARG;
        }

        // Build TrackableDeviceCaps with disconnected flag
        TrackableDeviceCaps caps(
            std::string(deviceID),
            TrackableDeviceCaps::DeviceClass::UNKNOWN,
            "disconnected",
            nullptr, nullptr, true /* disconnected */);

        return SendMsg(Channel::SERVICE,
                       caps.GetSendData(), caps.GetSendSize());
    }

    Result ClientTransportImpl::SendStats(
        StreamID streamID, const StatsSnapshot& statsSnapshot)
    {
        Result result = Result::FAIL;

        Statistics statsMessage(
            streamID,
            statsSnapshot.GetFullLatency(),
            statsSnapshot.GetClientLatency(),
            statsSnapshot.GetServerLatency(),
            statsSnapshot.GetEncoderLatency(),
            statsSnapshot.GetNetworkLatency(),
            statsSnapshot.GetDecoderLatency(),
            0.0f, // encryption time
            statsSnapshot.GetDecryptLatency(),
            statsSnapshot.GetDecoderQueueDepth(),
            statsSnapshot.GetAVDesync(),
            statsSnapshot.GetFramerate());

        result = SendMsg(Channel::SERVICE,
                         statsMessage.GetSendData(),
                         statsMessage.GetSendSize());

        if (result != Result::OK)
        {
            NLog::Error(LOG_TAG, "SendStats() Failed to send Stat Message");
        }

        return result;
    }

    Result ClientTransportImpl::SendApplicationMessage(
        const void* msg, size_t size)
    {
        return SendMsg(Channel::USER_DEFINED, msg, size);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ReceiverCallback — OnMessageReceived / OnTerminate
    // ─────────────────────────────────────────────────────────────────────────

    void ClientTransportImpl::OnMessageReceived(
        Session* session, Channel channel, int msgID,
        const void* msg, size_t messageSize)
    {
        std::shared_ptr<NCipher> pCipher;
        {
            std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
            pCipher = m_pCipher;
        }

        if (session == nullptr)
        {
            NLog::Error(LOG_TAG,
                "OnMessageReceived() - session pointer is nullptr");
            return;
        }

        if (pCipher == nullptr)
        {
            // No encryption — process directly
            ProcessMessage(session, channel, msgID, msg, messageSize);
        }
        else
        {
            // Decrypt then process
            size_t clearTextBufSize =
                pCipher->GetClearTextBufferSize(messageSize);
            std::vector<uint8_t> clearTextBuffer(clearTextBufSize);

            npts startDecrypt = HighPrecisionClock();
            size_t clearTextOfs = 0;
            size_t clearTextSize = 0;
            bool ok = pCipher->Decrypt(
                msg, messageSize,
                clearTextBuffer.data(), &clearTextOfs, &clearTextSize);
            npts decryptDuration = HighPrecisionClock() - startDecrypt;

            if (!ok)
            {
                NLog::Error(LOG_TAG,
                    "OnMessageReceived() - decryption failed");
            }
            else if (clearTextSize <= clearTextBufSize)
            {
                const uint8_t* messagePtr =
                    clearTextBuffer.data() + clearTextOfs;
                // Update decrypt stats if stats manager exists
                (void)decryptDuration;
                ProcessMessage(session, channel, msgID,
                               messagePtr, clearTextSize);
            }
            else
            {
                NLog::Error(LOG_TAG,
                    "OnMessageReceived() - decrypted size exceeds buffer");
            }
        }
    }

    void ClientTransportImpl::OnTerminate(
        Session* /*session*/, ReceiverCallback::TerminationReason reason)
    {
        ConnectionManagerCallback::TerminationReason termReason =
            ConnectionManagerCallback::TerminationReason::CLOSED_BY_SERVER;

        switch (reason)
        {
        case ReceiverCallback::TerminationReason::DISCONNECT:
            termReason =
                ConnectionManagerCallback::TerminationReason::CLOSED_BY_SERVER;
            break;
        case ReceiverCallback::TerminationReason::TIMEOUT:
            termReason =
                ConnectionManagerCallback::TerminationReason::TIMEOUT;
            break;
        default:
            NLog::Error(LOG_TAG,
                "OnTerminate - unexpected termination reason");
            break;
        }

        if (m_clientInitParameters.GetConnectionManagerCallback() != nullptr)
        {
            m_clientInitParameters.GetConnectionManagerCallback()
                ->OnConnectionTerminated(termReason);
        }

        // Stop latency thread
        m_LatencyThreadRunning.store(false);
        if (m_TurnaroundLatencyThread.joinable())
        {
            m_TurnaroundLatencyThread.join();
        }
    }


    // ─────────────────────────────────────────────────────────────────────────
    // Internal: SendMessageWithData, ProcessMessage, channel handlers
    // ─────────────────────────────────────────────────────────────────────────

    Result ClientTransportImpl::SendMessageWithData(
        Channel channel, Message* msg,
        const void* data, size_t dataSize)
    {
        NSDK_RETURN_IF_FALSE(msg != nullptr, Result::FAIL,
                             "SendMessageWithData() message missing");

        size_t messageSize = msg->GetSendSize() + 1 + dataSize;
        SendData buffer = SendData(new char[messageSize]);
        char* rawPtr = buffer.get();

        std::memcpy(rawPtr, msg->GetSendData(), msg->GetSendSize());
        rawPtr += msg->GetSendSize();
        *rawPtr++ = 0; // null separator between header and data

        if (dataSize > 0 && data != nullptr)
        {
            std::memcpy(rawPtr, data, dataSize);
        }

        return SendMsg(channel, buffer.get(), messageSize);
    }

    void ClientTransportImpl::ProcessMessage(
        Session* session, Channel channel, int msgID,
        const void* msg, size_t messageSize)
    {
        std::shared_ptr<ClientImpl> pClient;
        {
            std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
            pClient = m_pClient;
        }

        if (pClient == nullptr)
        {
            NLog::Error(LOG_TAG, "ProcessMessage - Client is missing");
        }
        else
        {
            // ClientImpl processes HELLO and CONNECTION_REFUSED first
            pClient->OnMessageReceived(session, channel, msgID,
                                       msg, messageSize);
        }

        switch (channel)
        {
        case Channel::SERVICE:
            OnServiceMessage(session, msg, messageSize);
            break;
        case Channel::VIDEO_OUT:
            OnVideoOutMessage(session, msg, messageSize);
            break;
        case Channel::AUDIO_OUT:
            OnAudioOutMessage(session, msg, messageSize);
            break;
        case Channel::AUDIO_IN:
            OnAudioInMessage(session, msg, messageSize);
            break;
        case Channel::SENSORS_IN:
            OnSensorsInMessage(session, msg, messageSize);
            break;
        case Channel::MISC_OUT:
            OnMiscOutMessage(session, msg, messageSize);
            break;
        case Channel::SENSORS_OUT:
            OnSensorsOutMessage(session, msg, messageSize);
            break;
        case Channel::USER_DEFINED:
            OnUserDefinedMessage(session, msg, messageSize);
            break;
        default:
            NLog::Error(LOG_TAG,
                "ProcessMessage() unexpected channel code");
            break;
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Service channel handler
    // ─────────────────────────────────────────────────────────────────────────

    void ClientTransportImpl::OnServiceMessage(
        Session* session, const void* msg, size_t messageSize)
    {
        uint8_t opCode = *(static_cast<const uint8_t*>(msg));

        switch (static_cast<SERVICE_OP_CODE>(opCode))
        {
        case SERVICE_OP_CODE::CONNECTION_REFUSED:
            NLog::Info(LOG_TAG, "OnServiceMessage() - CONNECTION_REFUSED");
            OnServiceConnectionRefused();
            break;
        case SERVICE_OP_CODE::SERVER_STAT:
            NLog::Info(LOG_TAG, "OnServiceMessage() - SERVER_STAT");
            OnServiceServerStat(session, msg, messageSize);
            break;
        case SERVICE_OP_CODE::CODECS_UPDATE:
        case SERVICE_OP_CODE::TRACKABLE_DEVICE_CAPS:
            // Ignored here — sensors thread managed by controller manager
            break;
        default:
            NLog::Info(LOG_TAG,
                "OnServiceMessage() - unhandled opcode");
            break;
        }
    }

    void ClientTransportImpl::OnServiceConnectionRefused()
    {
        if (m_clientInitParameters.GetConnectionManagerCallback() != nullptr)
        {
            m_clientInitParameters.GetConnectionManagerCallback()
                ->OnConnectionTerminated(
                    ConnectionManagerCallback::TerminationReason::CLOSED_BY_SERVER);
        }

        m_LatencyThreadRunning.store(false);
        if (m_TurnaroundLatencyThread.joinable())
        {
            m_TurnaroundLatencyThread.join();
        }
    }

    void ClientTransportImpl::OnServiceServerStat(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        ServerStat request;
        if (!request.ParseBuffer(msg, messageSize))
        {
            NLog::Error(LOG_TAG, "OnServiceServerStat - invalid JSON");
        }
        else if (m_clientInitParameters.GetVideoReceiverCallback() != nullptr)
        {
            // Pass stats as void* — concrete application casts to its own type.
            // For now, pass nullptr as stats (application can query server stats
            // through other mechanisms).
            StreamID videoStreamID = request.GetStreamID();
            m_clientInitParameters.GetVideoReceiverCallback()
                ->OnVideoServerStats(videoStreamID, nullptr);
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Video OUT channel handler
    // ─────────────────────────────────────────────────────────────────────────

    void ClientTransportImpl::OnVideoOutMessage(
        Session* session, const void* msg, size_t messageSize)
    {
        uint8_t opCode = *(static_cast<const uint8_t*>(msg));

        switch (static_cast<VIDEO_OP_CODE>(opCode))
        {
        case VIDEO_OP_CODE::INIT:
            NLog::Debug(LOG_TAG, "OnVideoOutMessage() - INIT");
            OnVideoOutInit(session, msg, messageSize);
            break;
        case VIDEO_OP_CODE::DATA:
            OnVideoOutData(session, msg, messageSize);
            break;
        case VIDEO_OP_CODE::QOS:
            // Not implemented by legacy server
            break;
        case VIDEO_OP_CODE::CURSOR:
            OnVideoOutCursor(session, msg, messageSize);
            break;
        default:
            NLog::Error(LOG_TAG,
                "OnVideoOutMessage() - invalid opcode");
            break;
        }
    }

    void ClientTransportImpl::OnVideoOutInit(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        VideoInit videoInit;
        if (!videoInit.ParseBuffer(msg, messageSize))
        {
            NLog::Error(LOG_TAG, "OnVideoOutInit - invalid JSON");
            return;
        }

        bool initResult = false;
        InitID initID = videoInit.GetID();
        StreamID videoStreamID = videoInit.GetStreamID();

        if (m_clientInitParameters.GetVideoReceiverCallback() != nullptr)
        {
            std::string codecID = videoInit.GetCodecID();
            NSize resolution = { videoInit.GetWidth(), videoInit.GetHeight() };
            NRect viewPort = videoInit.GetViewport();
            int32_t bitDepth = videoInit.GetBitDepth();
            bool foveated = videoInit.GetNonLinearScaling();

            // Init block follows JSON + null terminator
            size_t initBlockOfs = std::strlen(
                static_cast<const char*>(msg) + 1) + 2;
            const void* initBlock =
                static_cast<const uint8_t*>(msg) + initBlockOfs;

            NLog::Info(LOG_TAG,
                "Received Video Init: codec=%s res=%dx%d depth=%d",
                codecID.c_str(), resolution.width, resolution.height, bitDepth);

            initResult = m_clientInitParameters.GetVideoReceiverCallback()
                ->OnVideoInit(codecID.c_str(), videoStreamID, initID,
                              resolution, viewPort, bitDepth,
                              false, foveated,
                              initBlock, messageSize - initBlockOfs);
        }

        // Send acknowledgment
        VideoInitAck videoInitAck(initID, initResult, videoStreamID);
        SendMsg(Channel::VIDEO_OUT,
                videoInitAck.GetSendData(), videoInitAck.GetSendSize());
        NLog::Info(LOG_TAG,
            "OnVideoOutInit - sent VideoInitAck initID=%lld result=%d",
            initID, initResult);
    }

    void ClientTransportImpl::OnVideoOutData(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        VideoData videoData;
        if (!videoData.ParseBuffer(msg, messageSize))
        {
            NLog::Error(LOG_TAG, "OnVideoOutData - invalid JSON");
            return;
        }

        if (m_clientInitParameters.GetVideoReceiverCallback() == nullptr)
            return;

        ReceivableVideoFrame frame(
            nullptr,
            videoData.GetViewType(),
            videoData.GetOriginPts(),
            videoData.GetFrameNum(),
            videoData.GetDiscontinuity());

        // Frame data follows JSON + null terminator
        size_t frameBlockOfs = std::strlen(
            static_cast<const char*>(msg) + 1) + 2;
        const void* frameBlock =
            static_cast<const uint8_t*>(msg) + frameBlockOfs;

        transport_common::VideoFrame::SubframeType subFrameType =
            videoData.GetSubframeType();
        frame.SetPts(videoData.GetPts());
        frame.RegisterSubframe(0, messageSize - frameBlockOfs, subFrameType);

        if (!frame.ParseBuffer(frameBlock))
        {
            NLog::Error(LOG_TAG, "OnVideoOutData - invalid frame data");
            return;
        }

        StreamID streamID = videoData.GetStreamID();
        uint64_t frameNumber = videoData.GetFrameNum();
        bool frameProcessed = false;

        // First frame for this stream?
        if (m_FrameLossInfoMap.find(streamID) == m_FrameLossInfoMap.end())
        {
            if (subFrameType == transport_common::VideoFrame::SubframeType::IDR)
            {
                m_clientInitParameters.GetVideoReceiverCallback()
                    ->OnVideoFrame(streamID, frame);
                frameProcessed = true;
            }
            else
            {
                NLog::Error(LOG_TAG,
                    "First frame for stream is not IDR — requesting IDR");
                SendVideoForceUpdate(streamID, frameNumber, true);
            }
        }
        else // Not the first frame
        {
            if (subFrameType == transport_common::VideoFrame::SubframeType::IDR)
            {
                m_FrameLossInfoMap[streamID].m_IDRRequestSent = false;
                m_clientInitParameters.GetVideoReceiverCallback()
                    ->OnVideoFrame(streamID, frame);
                frameProcessed = true;
            }
            else
            {
                if (!m_FrameLossInfoMap[streamID].m_IDRRequestSent)
                {
                    uint64_t lastFrame =
                        m_FrameLossInfoMap[streamID].m_lastFrameNumbers;
                    if (frameNumber == (lastFrame + 1))
                    {
                        // In order — deliver
                        m_clientInitParameters.GetVideoReceiverCallback()
                            ->OnVideoFrame(streamID, frame);
                        frameProcessed = true;
                    }
                    else
                    {
                        // Out of order
                        SendVideoForceUpdate(streamID, frameNumber, false);
                    }
                }
                else
                {
                    // IDR requested but non-IDR arrived
                    SendVideoForceUpdate(streamID, frameNumber, true);
                }
            }
        }

        m_FrameLossInfoMap[streamID].m_lastFrameNumbers = frameNumber;

        if (frameProcessed)
        {
            // Update latency stats from server-side timestamps
            // statsManager->UpdateServerLatency(videoData.GetServerLatency());
            // statsManager->UpdateEncoderLatency(videoData.GetEncoderLatency());
        }
    }

    void ClientTransportImpl::OnVideoOutCursor(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        CursorData cursorData;
        if (!cursorData.ParseBuffer(msg, messageSize))
        {
            NLog::Error(LOG_TAG, "OnVideoOutCursor - invalid JSON");
            return;
        }

        if (m_clientInitParameters.GetCursorCallback() == nullptr)
            return;

        bool visible = cursorData.GetVisible();
        if (!visible)
        {
            m_clientInitParameters.GetCursorCallback()->OnCursorHidden();
            return;
        }

        int width  = cursorData.GetWidth();
        int height = cursorData.GetHeight();
        int pitch  = cursorData.GetPitch();

        if (width > 0 && height > 0 && pitch > 0)
        {
            // Allocate surface for cursor bitmap
            size_t surfaceSize = static_cast<size_t>(height * pitch);
            std::vector<uint8_t> cursorBitmap(surfaceSize);

            size_t messageLen = std::strlen(
                static_cast<const char*>(msg) + 1) + 1;
            const void* bitmapData =
                static_cast<const uint8_t*>(msg) + messageLen + 1;

            std::memcpy(cursorBitmap.data(), bitmapData, surfaceSize);

            NPoint hotspot = { cursorData.GetHotspotX(),
                               cursorData.GetHotspotY() };
            NSize resolution = { cursorData.GetCaptureResolutionX(),
                                 cursorData.GetCaptureResolutionY() };
            Cursor::Type type = cursorData.GetMonochrome()
                ? Cursor::Type::MONOCHROME
                : Cursor::Type::COLOR;

            Cursor cursor(cursorBitmap.data(), width, height, pitch,
                          hotspot, resolution, type);
            m_clientInitParameters.GetCursorCallback()
                ->OnCursorChanged(cursor);
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Audio OUT channel handler
    // ─────────────────────────────────────────────────────────────────────────

    void ClientTransportImpl::OnAudioOutMessage(
        Session* session, const void* msg, size_t messageSize)
    {
        uint8_t opCode = *(static_cast<const uint8_t*>(msg));

        switch (static_cast<AUDIO_OP_CODE>(opCode))
        {
        case AUDIO_OP_CODE::INIT:
            OnAudioOutInit(session, msg, messageSize);
            break;
        case AUDIO_OP_CODE::DATA:
            OnAudioOutData(session, msg, messageSize);
            break;
        default:
            NLog::Error(LOG_TAG,
                "OnAudioOutMessage() - invalid opcode");
            break;
        }
    }

    void ClientTransportImpl::OnAudioOutInit(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        AudioInit audioInit;
        if (!audioInit.ParseBuffer(msg, messageSize))
        {
            NLog::Error(LOG_TAG, "OnAudioOutInit - invalid JSON");
            return;
        }

        InitID initID = audioInit.GetID();
        StreamID streamID = audioInit.GetStreamID();
        bool initResult = false;

        if (m_clientInitParameters.GetAudioReceiverCallback() != nullptr)
        {
            std::string codecID = audioInit.GetCodecID();
            int32_t sampleRate = audioInit.GetSampleRate();
            int32_t channels   = audioInit.GetChannels();
            int32_t layout     = audioInit.GetChannelLayout();
            NAudioFormat format = static_cast<NAudioFormat>(audioInit.GetFormat());

            size_t initBlockOfs = std::strlen(
                static_cast<const char*>(msg) + 1) + 1;
            const void* initBlock =
                static_cast<const uint8_t*>(msg) + initBlockOfs + 1;

            initResult = m_clientInitParameters.GetAudioReceiverCallback()
                ->OnAudioInit(codecID.c_str(), streamID, initID,
                              channels, layout, sampleRate, format,
                              initBlock, messageSize - initBlockOfs - 1);
        }

        AudioInitAck audioInitAck(initID, initResult, streamID);
        SendMsg(Channel::AUDIO_OUT,
                audioInitAck.GetSendData(), audioInitAck.GetSendSize());
    }

    void ClientTransportImpl::OnAudioOutData(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        AudioData audioData;
        if (!audioData.ParseBuffer(msg, messageSize))
        {
            NLog::Error(LOG_TAG, "OnAudioOutData - invalid JSON");
            return;
        }

        if (m_clientInitParameters.GetAudioReceiverCallback() == nullptr)
            return;

        size_t messageLen = std::strlen(
            static_cast<const char*>(msg) + 1) + 1;
        const void* audioDataPtr =
            static_cast<const uint8_t*>(msg) + messageLen + 1;
        size_t audioDataSize = messageSize - messageLen - 1;
        size_t sizeToDecode = audioData.IsSizePresent()
            ? static_cast<size_t>(audioData.GetSize())
            : audioDataSize;

        // Allocate buffer and copy audio data
        NBufferPtr pBuffer = std::make_shared<NBuffer>(sizeToDecode);
        std::memcpy(pBuffer->GetNative(), audioDataPtr, sizeToDecode);
        pBuffer->SetPts(audioData.GetPts());

        if (audioData.GetDuration() > 0)
        {
            pBuffer->SetDuration(audioData.GetDuration());
        }

        ReceivableAudioBuffer buffer(
            pBuffer, audioData.GetSequenceNumber(),
            audioData.GetDiscontinuity());

        StreamID streamID = audioData.GetStreamID();
        m_clientInitParameters.GetAudioReceiverCallback()
            ->OnAudioBuffer(streamID, buffer);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Remaining channel handlers
    // ─────────────────────────────────────────────────────────────────────────

    void ClientTransportImpl::OnAudioInMessage(
        Session* session, const void* msg, size_t messageSize)
    {
        uint8_t opCode = *(static_cast<const uint8_t*>(msg));
        switch (static_cast<AUDIO_OP_CODE>(opCode))
        {
        case AUDIO_OP_CODE::INIT_REQUEST:
        {
            // Server requests client to re-send audio init (mic codec info)
            if (m_clientInitParameters.GetAudioReceiverCallback() != nullptr)
            {
                m_clientInitParameters.GetAudioReceiverCallback()
                    ->OnAudioInitRequest(DEFAULT_STREAM);
            }
            break;
        }
        case AUDIO_OP_CODE::INIT_ACK:
        {
            // Server acknowledged our audio init — mic pipeline is ready
            AudioInitAck ack;
            if (ack.ParseBuffer(msg, messageSize))
            {
                if (m_clientInitParameters.GetAudioReceiverCallback() != nullptr)
                {
                    m_clientInitParameters.GetAudioReceiverCallback()
                        ->OnAudioInitAck(ack.GetStreamID(), ack.GetID(), ack.GetAck());
                }
            }
            break;
        }
        default:
            NLog::Info(LOG_TAG,
                "OnAudioInMessage() - unhandled opcode");
            break;
        }
    }

    void ClientTransportImpl::OnSensorsOutMessage(
        Session* session, const void* msg, size_t messageSize)
    {
        uint8_t opCode = *(static_cast<const uint8_t*>(msg));

        switch (static_cast<SENSOR_OP_CODE>(opCode))
        {
        case SENSOR_OP_CODE::DEVICE_EVENT:
        {
            DeviceEvent data;
            data.ParseBuffer(msg, messageSize);

            InputControllerCallback* pICCallback =
                m_clientInitParameters.GetInputControllerCallback();
            if (pICCallback != nullptr)
            {
                const DeviceEvent::DataCollection& coll =
                    data.GetDataCollection();
                if (!coll.empty())
                {
                    const DeviceEvent::DataPair& dp = coll[0];
                    const char* controlID = dp.first.c_str();
                    const DeviceEvent::Data& deData = dp.second;

                    for (size_t i = 0; i < deData.size(); i++)
                    {
                        NVariant event;
                        deData[i].GetVariantValue(event);
                        pICCallback->OnControllerInputEvent(controlID, event);
                    }
                }
            }
            break;
        }
        default:
            NLog::Info(LOG_TAG,
                "OnSensorsOutMessage() - unhandled opcode");
            break;
        }
    }

    void ClientTransportImpl::OnMiscOutMessage(
        Session* session, const void* msg, size_t /*messageSize*/)
    {
        uint8_t opCode = *(static_cast<const uint8_t*>(msg));
        NLog::Info(LOG_TAG,
            "OnMiscOutMessage() - opcode %d", opCode);
    }

    void ClientTransportImpl::OnSensorsInMessage(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        // Server-to-client sensor messages (e.g., force feedback, haptics)
        uint8_t opCode = *(static_cast<const uint8_t*>(msg));

        switch (static_cast<SENSOR_OP_CODE>(opCode))
        {
        case SENSOR_OP_CODE::DEVICE_EVENT:
        {
            DeviceEvent data;
            data.ParseBuffer(msg, messageSize);

            InputControllerCallback* pICCallback =
                m_clientInitParameters.GetInputControllerCallback();
            if (pICCallback != nullptr)
            {
                const DeviceEvent::DataCollection& coll =
                    data.GetDataCollection();
                if (!coll.empty())
                {
                    const DeviceEvent::DataPair& dp = coll[0];
                    const char* controlID = dp.first.c_str();
                    const DeviceEvent::Data& deData = dp.second;

                    for (size_t i = 0; i < deData.size(); i++)
                    {
                        NVariant event;
                        deData[i].GetVariantValue(event);
                        pICCallback->OnControllerInputEvent(controlID, event);
                    }
                }
            }
            break;
        }
        default:
            NLog::Info(LOG_TAG,
                "OnSensorsInMessage() - unhandled opcode %d", opCode);
            break;
        }
    }

    void ClientTransportImpl::OnUserDefinedMessage(
        Session* /*session*/, const void* msg, size_t messageSize)
    {
        if (m_clientInitParameters.GetAppCallback() != nullptr)
        {
            m_clientInitParameters.GetAppCallback()
                ->OnAppMessage(msg, messageSize);
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // SendMsg — routes through session, handles encryption
    // ─────────────────────────────────────────────────────────────────────────

    transport_common::Result ClientTransportImpl::SendMsg(
        Channel channel, const void* msg, size_t msgLen)
    {
        transport_common::Result result = transport_common::Result::FAIL;

        Session* pSession = nullptr;
        {
            std::lock_guard<std::recursive_mutex> lock(m_SessionGuard);
            pSession = m_pSession;
        }

        NSDK_RETURN_IF_FALSE(pSession != nullptr, Result::FAIL,
                             "SendMsg(): session is nullptr");

        std::shared_ptr<NCipher> pCipher;
        {
            std::lock_guard<std::recursive_mutex> lock(m_CCCGuard);
            pCipher = m_pCipher;
        }

        if (pCipher == nullptr)
        {
            // Send unencrypted
            result = pSession->Send(channel,
                static_cast<uint8_t*>(const_cast<void*>(msg)), msgLen);
        }
        else
        {
            // Encrypt then send
            size_t cipherBufSize = pCipher->GetCipherTextBufferSize(msgLen);
            if (cipherBufSize == 0)
            {
                NLog::Error(LOG_TAG,
                    "SendMsg(): zero-length cipher buffer");
                return Result::FAIL;
            }

            std::vector<uint8_t> sendBuffer(cipherBufSize);
            size_t cipherTextSize = 0;

            if (pCipher->Encrypt(msg, msgLen,
                                 sendBuffer.data(), &cipherTextSize))
            {
                result = pSession->Send(channel,
                    sendBuffer.data(), cipherBufSize);
            }
            else
            {
                NLog::Error(LOG_TAG, "SendMsg(): Encrypt failed");
                result = Result::INVALID_ARG;
            }
        }

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // SendVideoForceUpdate — request IDR frame from server on frame loss
    // ─────────────────────────────────────────────────────────────────────────

    Result ClientTransportImpl::SendVideoForceUpdate(
        StreamID streamID, uint64_t frameNumber, bool IDRframe)
    {
        Result result = Result::FAIL;
        npts now = HighPrecisionClock();

        // Rate-limit IDR requests to max 2 per second (0.5s interval)
        if (now - m_FrameLossInfoMap[streamID].m_LastIDRRequestTime
            > NSDK_SECOND / 2)
        {
            VideoForceUpdate videoForceUpdate(streamID);
            result = SendMsg(Channel::VIDEO_OUT,
                             videoForceUpdate.GetSendData(),
                             videoForceUpdate.GetSendSize());

            NLog::Info(LOG_TAG,
                "Lost %s frame for stream %llu (recv %llu, expected %llu) "
                "— sending VideoForceUpdate",
                IDRframe ? "IDR" : "P-frame",
                streamID, frameNumber,
                m_FrameLossInfoMap[streamID].m_lastFrameNumbers);

            m_FrameLossInfoMap[streamID].m_LastIDRRequestTime = now;
            m_FrameLossInfoMap[streamID].m_IDRRequestSent = true;
        }

        return result;
    }

} // namespace nsdk::transport_nimbus
