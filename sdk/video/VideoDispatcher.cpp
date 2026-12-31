/*
 * NimbusStream SDK — Video Dispatcher (Implementation)
 *
 * AMD ref: sdk/video/VideoDispatcher.cpp
 * AMD equivalent: ssdk::video::VideoDispatcher
 * Namespace: nsdk::video
 *
 * GPU: NVIDIA (NVDEC decode pipeline)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VideoDispatcher.h"
#include "VideoReceiverPipeline.h"

namespace nsdk::video
{
    using namespace transport_common;

    VideoDispatcher::VideoDispatcher(VideoReceiverPipeline* pipeline)
        : m_Pipeline(pipeline)
    {
    }

    bool VideoDispatcher::OnVideoInit(
        const char* codec,
        StreamID /*streamID*/,
        int64_t initID,
        const NSize& streamResolution,
        const NRect& viewport,
        uint32_t bitDepth,
        bool stereoscopic,
        bool foveated,
        const void* initBlock,
        size_t initBlockSize)
    {
        if (m_Pipeline == nullptr || codec == nullptr)
        {
            return false;
        }

        if (initBlock == nullptr || initBlockSize == 0)
        {
            return false;
        }

        return m_Pipeline->OnInputChanged(
            codec,
            static_cast<transport_common::InitID>(initID),
            streamResolution,
            viewport,
            bitDepth,
            stereoscopic,
            foveated,
            initBlock,
            initBlockSize);
    }

    void VideoDispatcher::OnVideoFrame(
        StreamID /*streamID*/,
        const ReceivableVideoFrame& frame)
    {
        if (m_Pipeline == nullptr)
        {
            return;
        }

        // Extract each subframe and forward to the pipeline for decoding.
        // AMD pattern: iterate subframes, get buffer, submit individually.
        const size_t subframeCount = frame.GetSubframeCount();
        for (size_t i = 0; i < subframeCount; ++i)
        {
            NBufferPtr buf;
            if (!frame.GetSubframeBuffer(i, &buf) || buf == nullptr)
            {
                continue;
            }

            const auto subframeType = frame.GetSubframeType(i);
            const bool discontinuity = (i == 0) && frame.IsDiscontinuity();

            m_Pipeline->SubmitInput(
                buf->GetNative(),
                buf->GetSize(),
                subframeType,
                discontinuity);
        }
    }

    void VideoDispatcher::OnVideoServerStats(
        StreamID /*streamID*/,
        void* stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_LastServerStats = stats;
    }

} // namespace nsdk::video
