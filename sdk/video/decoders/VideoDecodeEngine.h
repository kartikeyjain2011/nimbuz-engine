/*
 * NimbusStream SDK — Abstract Video Decode Engine
 * AMD ref: sdk/video/decoders/VideoDecodeEngine.h
 * Namespace: nsdk::video
 *
 * Abstract base for NVDEC decoders (H.264, HEVC, AV1).
 * Wraps NVIDIA's official NvDecoder helper (SDK 12.0) for:
 *   - CUVID parser + decoder lifecycle
 *   - Capability checking (cuvidGetDecoderCaps)
 *   - Dynamic reconfiguration on resolution change
 *   - Async CUDA stream copy (luma + chroma planes)
 *   - Zero-latency mode for IPPP/All-Intra
 *   - AV1 SVC operating point selection
 *
 * Public API unchanged from hand-rolled version:
 *   Init(), SubmitInput(), QueryOutput(), Terminate()
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "../Defines.h"
#include "transports/transport-common/Video.h"

#include <cuda.h>
#include <NvDecoder/NvDecoder.h>

#include <memory>
#include <vector>
#include <mutex>
#include <deque>
#include <cstdint>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // VideoDecodeEngine — abstract NVDEC decoder base
    //
    // AMD equivalent: ssdk::video::VideoDecodeEngine
    //   - AMD wraps AMFComponent with SubmitInput/QueryOutput
    //   - We wrap NVIDIA's NvDecoder helper (CUVID parser + NVDEC decoder)
    //
    // Concrete subclasses (NvdecH264Decoder, NvdecHEVCDecoder, NvdecAV1Decoder)
    // set the codec type and any codec-specific parser parameters.
    //
    // Lifecycle:
    //   1. Construct with CUcontext
    //   2. Init(DecoderConfig, initBlock) — create NvDecoder + feed init data
    //   3. SubmitInput() / QueryOutput() loop
    //   4. Terminate() — destroy NvDecoder
    // ─────────────────────────────────────────────────────────────────────────

    class VideoDecodeEngine
    {
    public:
        typedef std::shared_ptr<VideoDecodeEngine> Ptr;

    protected:
        explicit VideoDecodeEngine(CUcontext cudaCtx);

    private:
        VideoDecodeEngine(const VideoDecodeEngine&) = delete;
        VideoDecodeEngine& operator=(const VideoDecodeEngine&) = delete;

    public:
        virtual ~VideoDecodeEngine();

        // ── Session lifecycle ────────────────────────────────────────────────

        /// Create NvDecoder and feed init block (SPS/PPS / SeqHdr).
        /// @param config     Decoder configuration (codec, resolution, format)
        /// @param initBlock  SPS/PPS (H.264/HEVC) or Sequence Header (AV1)
        /// @param initSize   Size of init block in bytes
        bool Init(const DecoderConfig& config, const void* initBlock, size_t initSize);

        /// Destroy NvDecoder, release all resources.
        bool Terminate();

        // ── Decode operations ────────────────────────────────────────────────

        /// Submit compressed bitstream for decoding.
        /// Handles slice accumulation (multiple slices → single frame).
        /// @param data       Compressed NAL units / OBU data
        /// @param size       Size in bytes
        /// @param pts        Presentation timestamp
        /// @param frameType  IDR/I/P/B classification
        bool SubmitInput(const void* data, size_t size, npts pts,
                         transport_common::VideoFrame::SubframeType frameType);

        /// Retrieve the next decoded frame as a CUDA device pointer.
        /// @param devPtr     Output: CUdeviceptr to decoded NV12/P010 surface
        /// @param pitch      Output: pitch of decoded surface
        /// @param pts        Output: presentation timestamp
        /// Returns false if no frame is available yet.
        bool QueryOutput(CUdeviceptr& devPtr, uint32_t& pitch, npts& pts);

        // ── Pure virtual — codec-specific ────────────────────────────────────

        /// Human-readable codec name.
        virtual const char* GetCodecName() const noexcept = 0;

        /// CUVID codec type (cudaVideoCodec_H264, _HEVC, _AV1).
        virtual cudaVideoCodec GetCuvidCodecType() const noexcept = 0;

        /// Whether this codec supports HDR decoding.
        virtual bool IsHDRSupported() const noexcept = 0;

        // ── Accessors ────────────────────────────────────────────────────────

        inline const DecoderConfig& GetConfig() const noexcept { return m_Config; }
        inline uint32_t GetWidth() const noexcept { return m_Config.width; }
        inline uint32_t GetHeight() const noexcept { return m_Config.height; }
        inline bool IsInitialized() const noexcept { return m_Initialized; }

    protected:
        CUcontext                       m_CudaCtx          = nullptr;
        std::unique_ptr<NvDecoder>      m_NvDec;

        DecoderConfig                   m_Config            = {};
        bool                            m_Initialized       = false;
        bool                            m_FirstFrame        = true;

        // Decoded frame queue (filled by NvDecoder::Decode + GetFrame)
        struct DecodedFrame
        {
            CUdeviceptr         devPtr  = 0;
            uint32_t            pitch   = 0;
            npts                pts     = 0;
        };
        std::deque<DecodedFrame> m_DecodedFrames;

        // Slice accumulation (AMD pattern: accumulate slices until full frame)
        std::vector<uint8_t>    m_SliceBuffer;
        npts                    m_SlicePts          = 0;

        mutable std::recursive_mutex      m_Guard;
        mutable std::recursive_mutex      m_InputGuard;
    };

} // namespace nsdk::video
