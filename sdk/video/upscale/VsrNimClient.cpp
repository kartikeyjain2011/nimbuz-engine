/*
 * NimbusStream SDK — VSR NIM Client (Implementation)
 *
 * Bidirectional-streaming gRPC client for NVIDIA VSR NIM. See VsrNimClient.h.
 *
 * The real implementation is compiled only when NSDK_ENABLE_VSR_NIM is defined
 * and the generated stubs (from vsr.proto / common.proto) are on the include
 * path. Generate the stubs with, e.g.:
 *
 *   protoc -I sdk/video/upscale/protos \
 *     --cpp_out=<gen> --grpc_out=<gen> \
 *     --plugin=protoc-gen-grpc=$(which grpc_cpp_plugin) \
 *     nvidia/video_processing/v1beta1/common.proto \
 *     nvidia/video_processing/v1beta1/vsr.proto
 *
 * and add <gen> plus the gRPC++/protobuf targets to the nsdk build with
 * -DNSDK_ENABLE_VSR_NIM. For guaranteed wire compatibility, prefer the
 * authoritative proto from the vsr-nim-compressed-video-quickstart:1.0.10
 * bundle over the reconstructed one in protos/.
 *
 * Namespace: nsdk::video::upscale
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VsrNimClient.h"
#include "../../transports/transport-nimbus/NLog.h"

namespace { constexpr const char* LOG_TAG = "VsrNimClient"; }

#ifdef NSDK_ENABLE_VSR_NIM

#include <grpcpp/grpcpp.h>
#include <grpcpp/create_channel.h>

// Generated from vsr.proto / common.proto.
#include "nvidia/video_processing/v1beta1/vsr.pb.h"
#include "nvidia/video_processing/v1beta1/vsr.grpc.pb.h"

#include <chrono>

namespace nsdk::video::upscale
{
    namespace vp = ::nvidia::video_processing::v1beta1;

    // ── Enum mapping: SDK-native → generated proto enums ────────────────────
    namespace
    {
        vp::StreamType MapStreamType(VsrStreamType t)
        {
            switch (t)
            {
                case VsrStreamType::GRPC: return vp::STREAM_TYPE_GRPC;
                case VsrStreamType::UDP:  return vp::STREAM_TYPE_UDP;
                case VsrStreamType::FILE: return vp::STREAM_TYPE_FILE;
            }
            return vp::STREAM_TYPE_UNSPECIFIED;
        }

        vp::VideoCodec MapCodec(VsrCodec c)
        {
            switch (c)
            {
                case VsrCodec::H264: return vp::VIDEO_CODEC_H264;
                case VsrCodec::HEVC: return vp::VIDEO_CODEC_HEVC;
                case VsrCodec::AV1:  return vp::VIDEO_CODEC_AV1;
            }
            return vp::VIDEO_CODEC_UNSPECIFIED;
        }

        vp::VideoQuality MapQuality(VsrQuality q)
        {
            switch (q)
            {
                case VsrQuality::HIGH:        return vp::VIDEO_QUALITY_HIGH;
                case VsrQuality::MEDIUM:      return vp::VIDEO_QUALITY_MEDIUM;
                case VsrQuality::LOW_LATENCY: return vp::VIDEO_QUALITY_LOW_LATENCY;
                case VsrQuality::LOSSLESS:    return vp::VIDEO_QUALITY_LOSSLESS;
            }
            return vp::VIDEO_QUALITY_UNSPECIFIED;
        }
    } // namespace

    // ── gRPC state (PIMPL) ──────────────────────────────────────────────────
    struct VsrNimClient::Impl
    {
        std::shared_ptr<grpc::Channel>                          channel;
        std::unique_ptr<vp::VideoSuperResolutionService::Stub>  stub;
        std::unique_ptr<grpc::ClientContext>                    context;
        std::unique_ptr<grpc::ClientReaderWriter<
            vp::StreamingVSRRequest, vp::StreamingVSRResponse>> stream;
    };

    bool VsrNimClient::IsSupported() noexcept { return true; }

    VsrNimClient::VsrNimClient() : m_impl(std::make_unique<Impl>()) {}

    VsrNimClient::~VsrNimClient() { Stop(); }

    bool VsrNimClient::Start(const VsrUpscaleConfig& config)
    {
        if (m_running.load())
        {
            NLog::Warning(LOG_TAG, "Start called while already running");
            return false;
        }

        std::string err;
        if (!config.Validate(err))
        {
            NLog::Error(LOG_TAG, "Invalid VSR config: %s", err.c_str());
            return false;
        }

        // Channel (insecure by default: VSR NIM sidecar is same-host / in-mesh).
        m_impl->channel = grpc::CreateChannel(
            config.endpoint, grpc::InsecureChannelCredentials());

        const auto deadline = std::chrono::system_clock::now() +
                              std::chrono::milliseconds(config.connectTimeoutMs);
        if (!m_impl->channel->WaitForConnected(deadline))
        {
            NLog::Error(LOG_TAG, "Timed out connecting to VSR NIM at %s",
                        config.endpoint.c_str());
            return false;
        }

        m_impl->stub    = vp::VideoSuperResolutionService::NewStub(m_impl->channel);
        m_impl->context = std::make_unique<grpc::ClientContext>();
        m_impl->stream  = m_impl->stub->ProcessVideo(m_impl->context.get());
        if (!m_impl->stream)
        {
            NLog::Error(LOG_TAG, "Failed to open ProcessVideo stream");
            return false;
        }

        // First message: the session configuration (VSRConfig).
        vp::StreamingVSRRequest req;
        vp::VSRConfig* cfg = req.mutable_config();

        vp::InputConfig* in = cfg->mutable_input_config();
        in->set_stream_type(MapStreamType(config.inputStreamType));
        in->set_codec(MapCodec(config.codec));
        if (config.inputStreamType == VsrStreamType::FILE)
            in->set_presigned_url(config.inputPresignedUrl);
        if (config.inputStreamType == VsrStreamType::UDP)
            in->set_rtp_endpoint(config.inputRtpEndpoint);

        vp::ModelConfig* model = cfg->mutable_model_config();
        model->mutable_target_resolution()->set_width(config.targetWidth);
        model->mutable_target_resolution()->set_height(config.targetHeight);
        model->set_quality_preset(MapQuality(config.quality));

        vp::OutputConfig* out = cfg->mutable_output_config();
        out->set_stream_type(MapStreamType(config.outputStreamType));
        out->set_codec(MapCodec(config.codec));
        if (config.outputStreamType == VsrStreamType::FILE)
            out->set_presigned_url(config.outputPresignedUrl);
        if (config.outputStreamType == VsrStreamType::UDP)
            out->set_rtp_endpoint(config.outputRtpEndpoint);

        if (!m_impl->stream->Write(req))
        {
            NLog::Error(LOG_TAG, "Failed to send VSRConfig");
            return false;
        }

        NLog::Info(LOG_TAG,
                   "VSR session started: %s %s -> %ux%u (%s) via %s",
                   ToProtoName(config.codec),
                   ToProtoName(config.inputStreamType),
                   config.targetWidth, config.targetHeight,
                   ToProtoName(config.quality),
                   config.endpoint.c_str());

        m_running = true;
        m_framesSubmitted = 0;
        m_framesReceived  = 0;
        m_readerThread = std::thread(&VsrNimClient::ReaderLoop, this);
        return true;
    }

    bool VsrNimClient::SubmitFrame(const uint8_t* data, size_t size, uint64_t pts, bool endOfStream)
    {
        if (!m_running.load() || !m_impl->stream)
            return false;

        vp::StreamingVSRRequest req;
        vp::MediaBuffer* mb = req.mutable_media();
        if (data && size > 0)
            mb->set_data(data, size);
        mb->set_pts(pts);
        mb->set_end_of_stream(endOfStream);

        if (!m_impl->stream->Write(req))
        {
            NLog::Error(LOG_TAG, "Write failed submitting frame (pts=%llu)",
                        (unsigned long long)pts);
            return false;
        }
        m_framesSubmitted.fetch_add(1);
        return true;
    }

    void VsrNimClient::Finish()
    {
        if (m_running.load() && m_impl->stream)
            m_impl->stream->WritesDone();
    }

    void VsrNimClient::ReaderLoop()
    {
        vp::StreamingVSRResponse resp;
        while (m_running.load() && m_impl->stream && m_impl->stream->Read(&resp))
        {
            if (resp.has_media())
            {
                const auto& mb = resp.media();
                m_framesReceived.fetch_add(1);
                if (m_onFrame)
                {
                    m_onFrame(reinterpret_cast<const uint8_t*>(mb.data().data()),
                              mb.data().size(), mb.pts(), mb.end_of_stream());
                }
            }
            else if (resp.has_status())
            {
                const auto& st = resp.status();
                if (m_onStatus)
                    m_onStatus(static_cast<int>(st.code()), st.message());
                if (st.code() == vp::VSRStatus::CODE_ERROR ||
                    st.code() == vp::VSRStatus::CODE_COMPLETED)
                    break;
            }
            resp.Clear();
        }

        // Finalize the RPC and surface non-OK status.
        if (m_impl->stream)
        {
            grpc::Status status = m_impl->stream->Finish();
            if (!status.ok() && m_onStatus)
                m_onStatus(static_cast<int>(vp::VSRStatus::CODE_ERROR),
                           status.error_message());
        }
        m_running = false;
    }

    void VsrNimClient::Stop()
    {
        if (!m_running.exchange(false))
        {
            if (m_readerThread.joinable()) m_readerThread.join();
            return;
        }
        if (m_impl->context) m_impl->context->TryCancel();
        if (m_readerThread.joinable()) m_readerThread.join();

        m_impl->stream.reset();
        m_impl->context.reset();
        m_impl->stub.reset();
        m_impl->channel.reset();
    }

} // namespace nsdk::video::upscale

#else // !NSDK_ENABLE_VSR_NIM — no-op fallback (zero gRPC dependency)

namespace nsdk::video::upscale
{
    struct VsrNimClient::Impl {};

    bool VsrNimClient::IsSupported() noexcept { return false; }

    VsrNimClient::VsrNimClient() = default;
    VsrNimClient::~VsrNimClient() = default;

    bool VsrNimClient::Start(const VsrUpscaleConfig& /*config*/)
    {
        NLog::Warning(LOG_TAG,
            "VSR NIM support not compiled in (rebuild with -DNSDK_ENABLE_VSR_NIM "
            "and the generated gRPC stubs to enable AI upscaling)");
        return false;
    }

    bool VsrNimClient::SubmitFrame(const uint8_t*, size_t, uint64_t, bool) { return false; }
    void VsrNimClient::Finish() {}
    void VsrNimClient::Stop() {}

} // namespace nsdk::video::upscale

#endif // NSDK_ENABLE_VSR_NIM
