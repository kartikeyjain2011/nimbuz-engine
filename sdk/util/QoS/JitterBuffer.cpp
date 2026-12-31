/*
 * NimbusStream SDK — Adaptive Jitter Buffer (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "JitterBuffer.h"

#include <chrono>
#include <cmath>
#include <algorithm>

namespace nsdk::util
{
    static int64_t NowUs()
    {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
    }

    JitterBuffer::JitterBuffer() = default;
    JitterBuffer::~JitterBuffer() = default;

    void JitterBuffer::Init(const Config& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config = config;
        Reset();
    }

    void JitterBuffer::Reset()
    {
        // Caller must hold lock or call from Init
        m_Frames.clear();
        m_NextSeqNum = 0;
        m_FirstFrame = true;
        m_LastArrivalUs = 0;
        m_LastPtsUs = 0;
        m_JitterEstimate = 0.0;
        m_TotalReceived = 0;
        m_TotalDelivered = 0;
        m_Reordered = 0;
        m_Duplicates = 0;
        m_LateDrops = 0;
    }

    bool JitterBuffer::Insert(JitterFrame::Ptr frame)
    {
        if (!frame) return false;

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        int64_t arrivalUs = NowUs();
        m_TotalReceived++;

        // First frame — initialize sequence tracking
        if (m_FirstFrame)
        {
            m_NextSeqNum = frame->seqNum;
            m_LastArrivalUs = arrivalUs;
            m_LastPtsUs = frame->pts;
            m_FirstFrame = false;
        }
        else
        {
            // Update jitter estimate
            int64_t arrivalDelta = arrivalUs - m_LastArrivalUs;
            int64_t ptsDelta = frame->pts - m_LastPtsUs;
            UpdateJitterEstimate(arrivalDelta, ptsDelta);
            m_LastArrivalUs = arrivalUs;
            m_LastPtsUs = frame->pts;
        }

        // Check for duplicate
        if (m_Frames.count(frame->seqNum) > 0)
        {
            m_Duplicates++;
            return false;
        }

        // Check if frame is too late (behind our delivery window)
        if (frame->seqNum < m_NextSeqNum)
        {
            m_LateDrops++;
            return false;
        }

        // Check if out of order
        if (frame->seqNum != m_NextSeqNum + static_cast<uint32_t>(m_Frames.size()))
        {
            m_Reordered++;
        }

        // Drop oldest frames if buffer is full
        while (m_Frames.size() >= m_Config.maxFrames && !m_Frames.empty())
        {
            m_Frames.erase(m_Frames.begin());
            m_NextSeqNum++;
            m_LateDrops++;
        }

        m_Frames[frame->seqNum] = std::move(frame);

        if (m_Config.adaptiveDepth)
        {
            AdaptDepth();
        }

        return true;
    }

    JitterFrame::Ptr JitterBuffer::Pop()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        auto it = m_Frames.find(m_NextSeqNum);
        if (it == m_Frames.end())
        {
            return nullptr;
        }

        auto frame = std::move(it->second);
        m_Frames.erase(it);
        m_NextSeqNum++;
        m_TotalDelivered++;
        return frame;
    }

    JitterFrame::Ptr JitterBuffer::Peek() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        auto it = m_Frames.find(m_NextSeqNum);
        if (it == m_Frames.end())
        {
            return nullptr;
        }
        return it->second;
    }

    void JitterBuffer::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Frames.clear();
    }

    JitterBuffer::Stats JitterBuffer::GetStats() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        Stats stats;
        stats.currentFrames = m_Frames.size();
        stats.targetDepthUs = m_Config.targetDepthUs;
        stats.totalReceived = m_TotalReceived;
        stats.totalDelivered = m_TotalDelivered;
        stats.reordered = m_Reordered;
        stats.duplicates = m_Duplicates;
        stats.lateDrops = m_LateDrops;
        stats.avgJitterUs = m_JitterEstimate;

        // Calculate current depth from PTS range
        if (m_Frames.size() >= 2)
        {
            auto first = m_Frames.begin();
            auto last = std::prev(m_Frames.end());
            stats.currentDepthUs = last->second->pts - first->second->pts;
        }

        return stats;
    }

    int64_t JitterBuffer::GetCurrentDepthUs() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Frames.size() < 2) return 0;

        auto first = m_Frames.begin();
        auto last = std::prev(m_Frames.end());
        return last->second->pts - first->second->pts;
    }

    bool JitterBuffer::HasFramesReady() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Frames.count(m_NextSeqNum) > 0;
    }

    void JitterBuffer::UpdateJitterEstimate(int64_t arrivalDeltaUs, int64_t ptsDeltaUs)
    {
        // RFC 3550 jitter calculation: exponential moving average
        double deviation = std::abs(static_cast<double>(arrivalDeltaUs - ptsDeltaUs));
        m_JitterEstimate += (deviation - m_JitterEstimate) / 16.0;
    }

    void JitterBuffer::AdaptDepth()
    {
        // Adjust target depth based on observed jitter
        // Target = 2 * jitter estimate, clamped to [min, max]
        int64_t newTarget = static_cast<int64_t>(m_JitterEstimate * 2.0);
        newTarget = std::max(newTarget, m_Config.minDepthUs);
        newTarget = std::min(newTarget, m_Config.maxDepthUs);
        m_Config.targetDepthUs = newTarget;
    }

} // namespace nsdk::util
