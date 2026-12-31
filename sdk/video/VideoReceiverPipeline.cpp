/*
 * NimbusStream SDK — Abstract Video Receiver Pipeline (Implementation)
 *
 * AMD ref: sdk/video/VideoReceiverPipeline.cpp
 * AMD equivalent: ssdk::video::VideoReceiverPipeline
 * Namespace: nsdk::video
 *
 * GPU: NVIDIA (NVDEC)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VideoReceiverPipeline.h"

#include <cstring>

namespace nsdk::video
{
    bool VideoReceiverPipeline::OnInputChanged(
        const char* codec,
        transport_common::InitID initID,
        const NSize& resolution,
        const NRect& viewport,
        uint32_t bitDepth,
        bool stereoscopic,
        bool foveated,
        const void* initBlock,
        size_t initBlockSize)
    {
        if (codec == nullptr || initBlock == nullptr || initBlockSize == 0)
        {
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        m_Codec         = codec;
        m_InitID        = initID;
        m_Resolution    = resolution;
        m_Viewport      = viewport;
        m_BitDepth      = bitDepth;
        m_Stereoscopic  = stereoscopic;
        m_Foveated      = foveated;

        m_InitBlock.resize(initBlockSize);
        std::memcpy(m_InitBlock.data(), initBlock, initBlockSize);

        return true;
    }

    bool VideoReceiverPipeline::GetLastInitBlock(std::vector<uint8_t>& outBlock) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_InitBlock.empty())
        {
            return false;
        }

        outBlock = m_InitBlock;
        return true;
    }

} // namespace nsdk::video
