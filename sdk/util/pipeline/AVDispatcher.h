/*
 * NimbusStream SDK — AV Dispatcher
 * AMD ref: ssdk::util::AVDispatcher (sdk/util/pipeline/AVDispatcher.h)
 * Namespace: nsdk::util
 *
 * Routes AV data to per-stream pipelines. Maintains a map of
 * StreamID → AVPipeline. Base class for AudioDispatcher and
 * VideoDispatcher.
 *
 * AMD mapping:
 *   amf::AMFContext          → not needed (we use PipelineData buffers)
 *   amf::AMFBuffer           → std::vector<uint8_t> for init blocks
 *   amf::AMFCriticalSection  → std::recursive_mutex
 *   amf::AMFLock             → std::lock_guard
 *   ssdk::transport_common:: → nsdk::transport_common::
 *   ssdk::util::AVPipeline   → nsdk::util::AVPipeline (forward-declared)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "PipelineSlot.h"
#include "transports/transport-common/Transport.h"

#include <map>
#include <mutex>
#include <memory>
#include <vector>
#include <cstdint>
#include <cstring>

namespace nsdk::util
{
    // Forward declaration — AVPipeline is a lightweight base class
    // for audio/video receive/transmit pipelines.
    class AVPipeline
    {
    public:
        typedef std::shared_ptr<AVPipeline> Ptr;

        virtual ~AVPipeline() = default;

        transport_common::InitID GetInitID() const noexcept { return m_InitID; }

    protected:
        AVPipeline() = default;
        void SetInitID(transport_common::InitID id) { m_InitID = id; }

        transport_common::InitID m_InitID = transport_common::INVALID_INIT_ID;
    };

    /// Routes AV data to per-stream pipelines.
    /// Base class for AudioDispatcher and VideoDispatcher.
    class AVDispatcher
    {
    public:
        typedef std::shared_ptr<AVDispatcher> Ptr;

    protected:
        AVDispatcher() = default;

    public:
        virtual ~AVDispatcher() = default;

        /// Register a pipeline for a specific stream ID.
        void RegisterPipelineForStream(transport_common::StreamID streamID, AVPipeline::Ptr pipeline);

        /// Unregister the pipeline for a specific stream ID.
        /// Returns true if a pipeline was found and removed.
        bool UnregisterPipelineForStream(transport_common::StreamID streamID);

    protected:
        /// Allocate a buffer and copy init block data into it.
        /// AMD equivalent: AllocAMFBufferForBlock — copies init data
        /// (SPS/PPS for H.264, VPS+SPS+PPS for HEVC, etc.) into a
        /// new buffer for downstream consumption.
        ///
        /// Returns true on success, false if initBlock is null or size is 0.
        bool AllocBufferForBlock(const void* initBlock, size_t initBlockSize,
                                 std::vector<uint8_t>& outBuffer);

    protected:
        mutable std::recursive_mutex m_Guard;

        typedef std::map<transport_common::StreamID, AVPipeline::Ptr> StreamPipelineMap;
        StreamPipelineMap m_StreamHandlers;
    };

} // namespace nsdk::util
