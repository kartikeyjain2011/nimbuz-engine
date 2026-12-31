/*
 * NimbusStream SDK — AV Dispatcher (Implementation)
 * AMD ref: ssdk::util::AVDispatcher (sdk/util/pipeline/AVDispatcher.cpp)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AVDispatcher.h"

namespace nsdk::util
{
    void AVDispatcher::RegisterPipelineForStream(transport_common::StreamID streamID, AVPipeline::Ptr pipeline)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_StreamHandlers[streamID] = std::move(pipeline);
    }

    bool AVDispatcher::UnregisterPipelineForStream(transport_common::StreamID streamID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_StreamHandlers.erase(streamID) != 0;
    }

    bool AVDispatcher::AllocBufferForBlock(const void* initBlock, size_t initBlockSize,
                                           std::vector<uint8_t>& outBuffer)
    {
        if (initBlock == nullptr || initBlockSize == 0)
        {
            return false;
        }

        outBuffer.resize(initBlockSize);
        std::memcpy(outBuffer.data(), initBlock, initBlockSize);
        return true;
    }

} // namespace nsdk::util
