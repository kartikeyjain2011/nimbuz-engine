/*
 * NimbusStream SDK — Monoscopic Video Input (Implementation)
 *
 * AMD ref: sdk/video/MonoscopicVideoInput.cpp
 * AMD equivalent: ssdk::video::MonoscopicVideoInput
 * Namespace: nsdk::video
 *
 * GPU: NVIDIA (NVDEC + CUDA)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MonoscopicVideoInput.h"
#include "decoders/NvdecDecoder.h"
#include "decoders/NvdecH264Decoder.h"
#include "decoders/NvdecHEVCDecoder.h"
#include "decoders/NvdecAV1Decoder.h"

#include <chrono>
#include <cstring>

namespace nsdk::video
{
    MonoscopicVideoInput::MonoscopicVideoInput(CUcontext ctx, Consumer& sink)
        : m_Sink(sink)
        , m_CudaCtx(ctx)
    {
    }

    MonoscopicVideoInput::~MonoscopicVideoInput()
    {
        Terminate();
    }

    bool MonoscopicVideoInput::Init(
        const char* codec,
        const NSize& resolution,
        uint32_t bitDepth,
        uint32_t frameRate,
        const void* initBlock,
        size_t initSize)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            return false;
        }

        if (codec == nullptr || initBlock == nullptr || initSize == 0)
        {
            return false;
        }

        // Create the appropriate NVDEC decoder based on codec string
        m_Decoder = CreateDecoder(codec);
        if (m_Decoder == nullptr)
        {
            return false;
        }

        // Configure decoder
        DecoderConfig config;
        config.codec    = codec;
        config.width    = static_cast<uint32_t>(resolution.width);
        config.height   = static_cast<uint32_t>(resolution.height);
        config.bitDepth = bitDepth;

        if (bitDepth == 10)
        {
            config.outputFormat = PixelFormat::YUV420_10BIT;
        }
        else
        {
            config.outputFormat = PixelFormat::NV12;
        }

        // Use frameRate as a hint for decoder buffer sizing.
        // Higher frame rates need more decode surfaces to avoid stalls.
        config.maxWidth  = static_cast<uint32_t>(resolution.width);
        config.maxHeight = static_cast<uint32_t>(resolution.height);

        if (!m_Decoder->Init(config, initBlock, initSize))
        {
            m_Decoder.reset();
            return false;
        }

        // Start the decode pump thread
        m_Running.store(true);
        m_PumpThread = std::thread(&MonoscopicVideoInput::PumpFrames, this);

        m_Initialized = true;
        return true;
    }

    void MonoscopicVideoInput::Terminate()
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            if (!m_Initialized)
            {
                return;
            }

            m_Initialized = false;
        }

        // Signal the pump thread to stop
        m_Running.store(false);
        m_QueueCV.notify_all();

        if (m_PumpThread.joinable())
        {
            m_PumpThread.join();
        }

        // Destroy the decoder
        if (m_Decoder != nullptr)
        {
            m_Decoder->Terminate();
            m_Decoder.reset();
        }

        // Clear any remaining queued frames
        {
            std::lock_guard<std::recursive_mutex> qlock(m_QueueGuard);
            m_InputQueue.clear();
        }
    }

    bool MonoscopicVideoInput::SubmitInput(
        const void* data,
        size_t size,
        transport_common::VideoFrame::SubframeType frameType,
        bool discontinuity)
    {
        if (data == nullptr || size == 0 || !m_Initialized)
        {
            return false;
        }

        InputFrame frame;
        frame.data.resize(size);
        std::memcpy(frame.data.data(), data, size);
        frame.frameType     = frameType;
        frame.discontinuity = discontinuity;

        {
            std::lock_guard<std::recursive_mutex> lock(m_QueueGuard);
            m_InputQueue.push_back(std::move(frame));
        }

        m_QueueCV.notify_one();
        return true;
    }

    VideoDecodeEngine::Ptr MonoscopicVideoInput::CreateDecoder(const char* codec)
    {
        if (codec == nullptr)
        {
            return nullptr;
        }

        // Select the appropriate NVDEC decoder based on codec string.
        // AMD pattern: factory method that creates codec-specific decoder.
        if (std::strcmp(codec, CODEC_H264) == 0)
        {
            return std::make_shared<NvdecH264Decoder>(m_CudaCtx);
        }
        else if (std::strcmp(codec, CODEC_HEVC) == 0)
        {
            return std::make_shared<NvdecHEVCDecoder>(m_CudaCtx);
        }
        else if (std::strcmp(codec, CODEC_AV1) == 0)
        {
            return std::make_shared<NvdecAV1Decoder>(m_CudaCtx);
        }

        return nullptr;
    }

    void MonoscopicVideoInput::PumpFrames()
    {
        // Decode pump loop:
        //   1. Wait for queued input frames
        //   2. Submit to NVDEC decoder
        //   3. Query decoded output
        //   4. Deliver to consumer

        while (m_Running.load())
        {
            InputFrame input;

            // Wait for input
            {
                std::unique_lock<std::recursive_mutex> lock(m_QueueGuard);
                m_QueueCV.wait_for(lock, std::chrono::milliseconds(5),
                    [this]() { return !m_InputQueue.empty() || !m_Running.load(); });

                if (!m_Running.load())
                {
                    break;
                }

                if (m_InputQueue.empty())
                {
                    // Even with no new input, check for pending decoded output
                    lock.unlock();
                    goto query_output;
                }

                input = std::move(m_InputQueue.front());
                m_InputQueue.pop_front();
            }

            // Submit compressed data to the NVDEC decoder
            if (m_Decoder != nullptr && !input.data.empty())
            {
                // Use PTS=0 for now; the decoder extracts PTS from the bitstream
                m_Decoder->SubmitInput(
                    input.data.data(),
                    input.data.size(),
                    0, // pts — extracted by CUVID parser
                    input.frameType);
            }

        query_output:
            // Query decoded frames and deliver to consumer
            if (m_Decoder != nullptr)
            {
                CUdeviceptr devPtr = 0;
                uint32_t pitch = 0;
                npts pts = 0;

                while (m_Decoder->QueryOutput(devPtr, pitch, pts))
                {
                    m_Sink.OnVideoFrame(devPtr, pitch, pts);
                }
            }
        }
    }

} // namespace nsdk::video
