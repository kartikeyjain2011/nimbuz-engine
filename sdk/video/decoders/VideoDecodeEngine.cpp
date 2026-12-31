/*
 * NimbusStream SDK — Abstract Video Decode Engine (Implementation)
 * AMD ref: sdk/video/decoders/VideoDecodeEngine.cpp
 * Namespace: nsdk::video
 *
 * Wraps NVIDIA's NvDecoder helper (SDK 12.0).
 * NvDecoder handles: parser creation, callbacks, decoder creation with
 * capability checking, frame buffer management, async CUDA copy.
 *
 * We add: slice accumulation (AMD pattern), first-frame IDR gating,
 * DecodedFrame queue for QueryOutput compatibility.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VideoDecodeEngine.h"

#include <cstring>
#include <algorithm>
#include <iostream>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    VideoDecodeEngine::VideoDecodeEngine(CUcontext cudaCtx)
        : m_CudaCtx(cudaCtx)
    {
    }

    VideoDecodeEngine::~VideoDecodeEngine()
    {
        Terminate();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Init — create NvDecoder, feed init block (SPS/PPS / SeqHdr)
    //
    // NvDecoder constructor creates the CUVID parser with all callbacks.
    // The parser triggers HandleVideoSequence which creates the NVDEC decoder
    // with full capability checking (cuvidGetDecoderCaps).
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoDecodeEngine::Init(const DecoderConfig& config,
                                  const void* initBlock, size_t initSize)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            Terminate();
        }

        m_Config = config;
        m_FirstFrame = true;
        m_DecodedFrames.clear();
        m_SliceBuffer.clear();

        try
        {
            // NvDecoder constructor:
            //   - Creates CUVID parser with sequence/decode/display callbacks
            //   - bUseDeviceFrame=true: decoded frames stay on GPU (CUdeviceptr)
            //   - bLowLatency=true: ulMaxDisplayDelay=0 (display immediately)
            //   - bDeviceFramePitched=true: pitched allocation for NVENC compat
            //   - force_zero_latency=true: bypass parser display reordering entirely
            //     (calls HandlePictureDisplay directly from HandlePictureDecode)
            //     Optimal for cloud gaming IPPP streams with no B-frame reordering.
            //   - maxWidth/maxHeight: for dynamic resolution change support
            m_NvDec = std::make_unique<NvDecoder>(
                m_CudaCtx,
                true,                       // bUseDeviceFrame — GPU memory
                GetCuvidCodecType(),         // codec from concrete subclass
                true,                        // bLowLatency — streaming decode
                true,                        // bDeviceFramePitched — pitched alloc
                nullptr,                     // pCropRect — no crop
                nullptr,                     // pResizeDim — no resize
                false,                       // extract_user_SEI_Message
                static_cast<int>(config.maxWidth > 0 ? config.maxWidth : 3840),
                static_cast<int>(config.maxHeight > 0 ? config.maxHeight : 2160),
                1000,                        // clkRate (microseconds)
                true                         // force_zero_latency — no display reorder
            );
        }
        catch (const NVDECException& e)
        {
            std::cerr << "[VideoDecodeEngine] NvDecoder create failed: " << e.what() << std::endl;
            m_NvDec.reset();
            return false;
        }

        // Feed init block (SPS/PPS for H.264/HEVC, Sequence Header for AV1)
        // This triggers HandleVideoSequence inside NvDecoder which creates
        // the NVDEC decoder with capability checking.
        if (initBlock != nullptr && initSize > 0)
        {
            try
            {
                int nFrames = m_NvDec->Decode(
                    static_cast<const uint8_t*>(initBlock),
                    static_cast<int>(initSize),
                    CUVID_PKT_ENDOFSTREAM,  // signal end of init data
                    0                        // timestamp
                );

                // Drain any frames produced by init block (unlikely but safe)
                for (int i = 0; i < nFrames; i++)
                {
                    int64_t ts = 0;
                    uint8_t* pFrame = m_NvDec->GetFrame(&ts);
                    if (pFrame)
                    {
                        DecodedFrame df;
                        df.devPtr = reinterpret_cast<CUdeviceptr>(pFrame);
                        df.pitch  = static_cast<uint32_t>(m_NvDec->GetDeviceFramePitch());
                        df.pts    = static_cast<npts>(ts);
                        m_DecodedFrames.push_back(df);
                    }
                }

                // Reset EOS: send empty packet to clear the EOS state
                m_NvDec->Decode(nullptr, 0, 0, 0);
            }
            catch (const NVDECException& e)
            {
                std::cerr << "[VideoDecodeEngine] Init block decode failed: " << e.what() << std::endl;
                m_NvDec.reset();
                return false;
            }
        }

        m_Initialized = true;

        std::cerr << "[VideoDecodeEngine] " << GetCodecName()
                  << " decoder ready (NvDecoder SDK 12.0)"
                  << std::endl;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Terminate
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoDecodeEngine::Terminate()
    {
        // NvDecoder destructor handles:
        //   - cuvidDestroyVideoParser
        //   - cuvidDestroyDecoder
        //   - cuMemFree for all device frame buffers
        //   - cuvidCtxLockDestroy
        m_NvDec.reset();

        m_DecodedFrames.clear();
        m_SliceBuffer.clear();
        m_Initialized = false;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // SubmitInput — feed compressed data to NvDecoder
    //
    // AMD pattern: accumulate slices until a full frame arrives, then submit.
    // For streaming, most frames arrive as single NAL units (no slicing).
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoDecodeEngine::SubmitInput(const void* data, size_t size, npts pts,
                                         transport_common::VideoFrame::SubframeType frameType)
    {
        if (!m_Initialized || !m_NvDec || data == nullptr || size == 0)
        {
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(m_InputGuard);

        // First frame after init must be IDR/I — drop anything else
        if (m_FirstFrame &&
            frameType != transport_common::VideoFrame::SubframeType::IDR &&
            frameType != transport_common::VideoFrame::SubframeType::I)
        {
            return false;
        }

        // Slice accumulation (AMD pattern: accumulate slices with same PTS)
        if (frameType == transport_common::VideoFrame::SubframeType::SLICE)
        {
            // AMD pattern: if new slice has different PTS, drop accumulated slices
            if (!m_SliceBuffer.empty() && m_SlicePts != pts)
            {
                std::cerr << "[VideoDecodeEngine] Slice PTS mismatch: expected "
                          << m_SlicePts << " got " << pts << ", dropping accumulated slices"
                          << std::endl;
                m_SliceBuffer.clear();
            }
            size_t prevSize = m_SliceBuffer.size();
            m_SliceBuffer.resize(prevSize + size);
            std::memcpy(m_SliceBuffer.data() + prevSize, data, size);
            m_SlicePts = pts;
            return true;
        }

        // Full frame or last slice — combine if slices were accumulated
        const uint8_t* frameData = static_cast<const uint8_t*>(data);
        int frameSize = static_cast<int>(size);
        std::vector<uint8_t> combined;

        if (!m_SliceBuffer.empty())
        {
            combined.resize(m_SliceBuffer.size() + size);
            std::memcpy(combined.data(), m_SliceBuffer.data(), m_SliceBuffer.size());
            std::memcpy(combined.data() + m_SliceBuffer.size(), data, size);
            frameData = combined.data();
            frameSize = static_cast<int>(combined.size());
            m_SliceBuffer.clear();
        }

        // Feed to NvDecoder — it handles parser + decode + display internally
        // CUVID_PKT_ENDOFPICTURE tells the parser this packet is a complete picture,
        // avoiding parser buffering latency (NVIDIA SDK best practice for streaming).
        try
        {
            int nFrames = m_NvDec->Decode(
                frameData,
                frameSize,
                CUVID_PKT_TIMESTAMP | CUVID_PKT_ENDOFPICTURE,
                static_cast<int64_t>(pts)
            );

            // Retrieve all decoded frames and queue them
            for (int i = 0; i < nFrames; i++)
            {
                int64_t ts = 0;
                uint8_t* pFrame = m_NvDec->GetFrame(&ts);
                if (pFrame)
                {
                    DecodedFrame df;
                    df.devPtr = reinterpret_cast<CUdeviceptr>(pFrame);
                    df.pitch  = static_cast<uint32_t>(m_NvDec->GetDeviceFramePitch());
                    df.pts    = static_cast<npts>(ts);

                    std::lock_guard<std::recursive_mutex> qlock(m_Guard);
                    m_DecodedFrames.push_back(df);
                }
            }

            if (nFrames > 0)
            {
                m_FirstFrame = false;
            }
        }
        catch (const NVDECException& e)
        {
            std::cerr << "[VideoDecodeEngine] Decode failed: " << e.what() << std::endl;
            return false;
        }

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // QueryOutput — pop decoded frame from queue
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoDecodeEngine::QueryOutput(CUdeviceptr& devPtr, uint32_t& pitch, npts& pts)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_DecodedFrames.empty())
        {
            return false;
        }

        DecodedFrame frame = m_DecodedFrames.front();
        m_DecodedFrames.pop_front();

        devPtr = frame.devPtr;
        pitch = frame.pitch;
        pts = frame.pts;
        return true;
    }

} // namespace nsdk::video
