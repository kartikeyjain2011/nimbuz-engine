/*
 * NimbusStream SDK — Adaptive Jitter Buffer
 * AMD ref: sdk/util/QoS/ (ssdk jitter buffer)
 * Namespace: nsdk::util
 *
 * Reorders and smooths incoming media frames to compensate for
 * network jitter. Dynamically adjusts buffer depth based on
 * observed jitter statistics.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <cstddef>
#include <memory>
#include <mutex>
#include <map>
#include <functional>

namespace nsdk::util
{
    struct JitterFrame
    {
        typedef std::shared_ptr<JitterFrame> Ptr;

        const void* data        = nullptr;
        size_t      size        = 0;
        int64_t     pts         = 0;    // Presentation timestamp (us)
        uint32_t    seqNum      = 0;    // Sequence number
        uint32_t    flags       = 0;
        bool        isKeyFrame  = false;
    };

    class JitterBuffer
    {
    public:
        typedef std::shared_ptr<JitterBuffer> Ptr;

        struct Config
        {
            int64_t     minDepthUs      = 20'000;   // 20ms minimum buffer
            int64_t     maxDepthUs      = 200'000;  // 200ms maximum buffer
            int64_t     targetDepthUs   = 50'000;   // 50ms target buffer
            size_t      maxFrames       = 120;      // Max frames in buffer
            bool        adaptiveDepth   = true;     // Auto-adjust depth
        };

        struct Stats
        {
            size_t      currentFrames   = 0;
            int64_t     currentDepthUs  = 0;
            int64_t     targetDepthUs   = 0;
            uint64_t    totalReceived   = 0;
            uint64_t    totalDelivered  = 0;
            uint64_t    reordered       = 0;
            uint64_t    duplicates      = 0;
            uint64_t    lateDrops       = 0;
            double      avgJitterUs     = 0.0;
        };

        JitterBuffer();
        ~JitterBuffer();

        void Init(const Config& config);
        void Reset();

        /// Insert a frame into the jitter buffer.
        bool Insert(JitterFrame::Ptr frame);

        /// Get the next frame ready for presentation.
        /// Returns nullptr if no frame is ready yet.
        JitterFrame::Ptr Pop();

        /// Peek at the next frame without removing it.
        JitterFrame::Ptr Peek() const;

        /// Flush all buffered frames.
        void Flush();

        /// Get current buffer statistics.
        Stats GetStats() const;

        /// Get current buffer depth in microseconds.
        int64_t GetCurrentDepthUs() const;

        /// Check if the buffer has frames ready.
        bool HasFramesReady() const;

    private:
        void UpdateJitterEstimate(int64_t arrivalDeltaUs, int64_t ptsDeltaUs);
        void AdaptDepth();

        Config                                  m_Config;
        std::map<uint32_t, JitterFrame::Ptr>    m_Frames;   // Ordered by seqNum
        uint32_t                                m_NextSeqNum = 0;
        bool                                    m_FirstFrame = true;

        // Jitter estimation
        int64_t     m_LastArrivalUs     = 0;
        int64_t     m_LastPtsUs         = 0;
        double      m_JitterEstimate    = 0.0;  // Exponential moving average

        // Stats
        uint64_t    m_TotalReceived     = 0;
        uint64_t    m_TotalDelivered    = 0;
        uint64_t    m_Reordered         = 0;
        uint64_t    m_Duplicates        = 0;
        uint64_t    m_LateDrops         = 0;

        mutable std::recursive_mutex m_Guard;
    };

} // namespace nsdk::util
