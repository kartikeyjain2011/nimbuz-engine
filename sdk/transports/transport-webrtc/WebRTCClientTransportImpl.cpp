/*
 * NimbusStream SDK -- WebRTC Client Transport Implementation (libdatachannel)
 *
 * Stub implementation — the primary use case is the SERVER side.
 * Client-side WebRTC is handled by the browser (web-app/src/lib/webrtc-client.ts).
 * This native client exists for testing and native client applications only.
 *
 * Per NVIDIA architecture: the browser IS the client. It uses standard
 * RTCPeerConnection (JavaScript) to connect to the server's signaling
 * WebSocket, exchange SDP/ICE, and receive H.264 RTP + Opus RTP.
 * No native C++ client is needed for production.
 *
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#include "WebRTCClientTransportImpl.h"
#include "../transport-nimbus/NLog.h"

namespace
{
    static constexpr const char* LOG_TAG = "WebRTCClientTransport";
}

namespace nsdk::transport_webrtc
{
    using namespace nsdk::transport_common;

    WebRTCClientTransportImpl::WebRTCClientTransportImpl() {}

    WebRTCClientTransportImpl::~WebRTCClientTransportImpl()
    {
        Shutdown();
    }

    // -- Lifecycle --

    Result WebRTCClientTransportImpl::Start(const ClientInitParameters& params)
    {
        m_connCallback = params.GetConnectionManagerCallback();
        m_videoCallback = params.GetVideoReceiverCallback();
        m_audioCallback = params.GetAudioReceiverCallback();
        m_inputCallback = params.GetInputControllerCallback();
        return Result::OK;
    }

    Result WebRTCClientTransportImpl::Shutdown()
    {
        Disconnect();
        return Result::OK;
    }

    // -- Discovery & Connection --

    Result WebRTCClientTransportImpl::FindServers()
    {
        // WebRTC clients connect directly via signaling URL — no discovery needed
        return Result::OK;
    }

    Result WebRTCClientTransportImpl::Connect(const char* url)
    {
        if (!url) return Result::INVALID_ARG;
        NLog::Info(LOG_TAG, "Connect to %s -- stub (use browser WebRTC client)", url);
        // TODO: Implement native WebRTC client using libdatachannel for testing
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::Disconnect()
    {
        if (!m_connected.exchange(false))
            return Result::NOT_RUNNING;

        // Native client is a stub; nothing to tear down (browser is the client).
        return Result::OK;
    }

    bool WebRTCClientTransportImpl::IsConnected() const noexcept
    {
        return m_connected.load();
    }

    // -- Stream subscription --

    Result WebRTCClientTransportImpl::SubscribeToVideoStream(StreamID streamID)
    {
        (void)streamID;
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::SubscribeToAudioStream(StreamID streamID)
    {
        (void)streamID;
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::UnsubscribeFromVideoStream(StreamID streamID)
    {
        (void)streamID;
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::UnsubscribeFromAudioStream(StreamID streamID)
    {
        (void)streamID;
        return Result::NOT_SUPPORTED;
    }

    // -- Video (reverse streaming: client → server) --

    Result WebRTCClientTransportImpl::SendVideoInit(
        const char* codec, StreamID streamID, InitID initID,
        const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
        const void* initBlock, size_t initBlockSize)
    {
        (void)codec; (void)streamID; (void)initID;
        (void)streamResolution; (void)viewport; (void)bitDepth;
        (void)initBlock; (void)initBlockSize;
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::SendVideoFrame(
        StreamID streamID, const TransmittableVideoFrame& frame)
    {
        (void)streamID; (void)frame;
        return Result::NOT_SUPPORTED;
    }

    // -- Audio (reverse streaming: client → server) --

    Result WebRTCClientTransportImpl::SendAudioInit(
        const char* codec, StreamID streamID, InitID initID,
        NAudioFormat format, uint32_t channels, uint32_t layout, uint32_t samplingRate,
        const void* initBlock, size_t initBlockSize)
    {
        (void)codec; (void)streamID; (void)initID;
        (void)format; (void)channels; (void)layout; (void)samplingRate;
        (void)initBlock; (void)initBlockSize;
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::SendAudioBuffer(
        StreamID streamID, const TransmittableAudioBuffer& buf)
    {
        (void)streamID; (void)buf;
        return Result::NOT_SUPPORTED;
    }

    // -- Controllers --

    Result WebRTCClientTransportImpl::SendControllerEvent(
        const char* controlID, const NCtlEvent& event)
    {
        (void)controlID; (void)event;
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::SendTrackableDevicePose(
        const char* deviceID, const Pose& pose)
    {
        (void)deviceID; (void)pose;
        return Result::NOT_SUPPORTED;
    }

    // -- Device management --

    Result WebRTCClientTransportImpl::SendDeviceConnected(
        const char* deviceID, NCtlDeviceType eType, const char* description)
    {
        (void)deviceID; (void)eType; (void)description;
        return Result::NOT_SUPPORTED;
    }

    Result WebRTCClientTransportImpl::SendDeviceDisconnected(const char* deviceID)
    {
        (void)deviceID;
        return Result::NOT_SUPPORTED;
    }

    // -- Statistics --

    Result WebRTCClientTransportImpl::SendStats(
        StreamID streamID, const StatsSnapshot& statsSnapshot)
    {
        (void)streamID; (void)statsSnapshot;
        return Result::NOT_SUPPORTED;
    }

    // -- Application messages --

    Result WebRTCClientTransportImpl::SendApplicationMessage(
        const void* msg, size_t size)
    {
        (void)msg; (void)size;
        // Native client is a stub; the browser client handles app messages.
        return Result::NOT_SUPPORTED;
    }

    // -- Internal --

    void WebRTCClientTransportImpl::SetupPeerConnection()
    {
        // TODO: Implement for native client testing
    }

    void WebRTCClientTransportImpl::OnSignalingMessage(const std::string& message)
    {
        (void)message;
        // TODO: Implement for native client testing
    }

} // namespace nsdk::transport_webrtc
