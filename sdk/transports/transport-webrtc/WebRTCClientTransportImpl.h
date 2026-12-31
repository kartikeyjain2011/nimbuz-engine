/*
 * NimbusStream SDK -- WebRTC Client Transport Implementation (stub)
 *
 * AMD reference: transport-amd/ClientTransportImpl.h
 * NVIDIA reference: Omniverse StreamSDK IClient (webrtc type)
 *
 * The production client is the BROWSER (web-app/src/lib/webrtc-client.ts), which
 * uses the standard JavaScript RTCPeerConnection to connect to the server's
 * signaling WebSocket and receive H.264/HEVC RTP + Opus RTP. This native C++
 * client is a stub retained only to satisfy the ClientTransport interface for
 * native test harnesses; it carries no WebRTC engine dependency.
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../transport-common/ClientTransport.h"

#include <map>
#include <mutex>
#include <atomic>
#include <memory>
#include <thread>
#include <string>
#include <functional>

namespace nsdk::transport_webrtc
{
    using namespace nsdk::transport_common;

    class WebRTCClientTransportImpl : public ClientTransport
    {
    public:
        typedef std::shared_ptr<WebRTCClientTransportImpl> Ptr;

        WebRTCClientTransportImpl();
        ~WebRTCClientTransportImpl() override;

        // -- ClientTransport interface: Lifecycle --
        Result Start(const ClientInitParameters& params) override;
        Result Shutdown() override;

        // -- ClientTransport interface: Discovery & Connection --
        Result FindServers() override;
        Result Connect(const char* url) override;
        Result Disconnect() override;

        // -- ClientTransport interface: Stream subscription --
        Result SubscribeToVideoStream(StreamID streamID = DEFAULT_STREAM) override;
        Result SubscribeToAudioStream(StreamID streamID = DEFAULT_STREAM) override;
        Result UnsubscribeFromVideoStream(StreamID streamID = DEFAULT_STREAM) override;
        Result UnsubscribeFromAudioStream(StreamID streamID = DEFAULT_STREAM) override;

        // -- ClientTransport interface: Video (reverse streaming) --
        Result SendVideoInit(const char* codec, StreamID streamID, InitID initID,
                             const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                             const void* initBlock, size_t initBlockSize) override;
        Result SendVideoFrame(StreamID streamID, const TransmittableVideoFrame& frame) override;

        // -- ClientTransport interface: Audio (reverse streaming) --
        Result SendAudioInit(const char* codec, StreamID streamID, InitID initID,
                             NAudioFormat format, uint32_t channels, uint32_t layout, uint32_t samplingRate,
                             const void* initBlock, size_t initBlockSize) override;
        Result SendAudioBuffer(StreamID streamID, const TransmittableAudioBuffer& buf) override;

        // -- ClientTransport interface: Controllers --
        Result SendControllerEvent(const char* controlID, const NCtlEvent& event) override;
        Result SendTrackableDevicePose(const char* deviceID, const Pose& pose) override;

        // -- ClientTransport interface: Device management --
        Result SendDeviceConnected(const char* deviceID, NCtlDeviceType eType, const char* description) override;
        Result SendDeviceDisconnected(const char* deviceID) override;

        // -- ClientTransport interface: Statistics --
        Result SendStats(StreamID streamID, const StatsSnapshot& statsSnapshot) override;

        // -- ClientTransport interface: Application messages --
        Result SendApplicationMessage(const void* msg, size_t size) override;

        // -- Query --
        bool IsConnected() const noexcept;

    private:
        void SetupPeerConnection();
        void OnSignalingMessage(const std::string& message);

    private:
        std::atomic<bool>                       m_connected{false};
        mutable std::mutex                      m_mutex;

        // Callbacks from ClientInitParameters
        ConnectionManagerCallback*              m_connCallback = nullptr;
        VideoReceiverCallback*                  m_videoCallback = nullptr;
        AudioReceiverCallback*                  m_audioCallback = nullptr;
        InputControllerCallback*                m_inputCallback = nullptr;
    };

} // namespace nsdk::transport_webrtc
