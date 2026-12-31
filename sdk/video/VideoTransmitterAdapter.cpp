/*
 * NimbusStream SDK — Video Transmitter Adapter (Implementation)
 *
 * AMD ref: sdk/video/VideoTransmitterAdapter.cpp + sdk/util/pipeline/AVTransmitterAdapter.cpp
 * Namespace: nsdk::video
 *
 * AMD pattern (followed 1:1):
 *   - Constructor takes (ServerTransport::Ptr, StreamID, QoS::Ptr)
 *   - RegisterSession/UnregisterSession/UpdateSession for per-session tracking
 *   - SendVideoInit broadcasts to all registered sessions
 *   - SendVideoFrame broadcasts + feeds QoS with VideoOutputStats
 *   - SendInitToSession sends to one specific session
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VideoTransmitterAdapter.h"

#include <cstring>
#include <cstdio>
#include <atomic>

namespace nsdk::video
{
    using namespace transport_common;

    VideoTransmitterAdapter::VideoTransmitterAdapter(
        ServerTransport::Ptr transport,
        StreamID streamID,
        util::QoS::Ptr qos)
        : m_Transport(std::move(transport))
        , m_StreamID(streamID)
        , m_QoS(std::move(qos))
    {
    }

    // ── Session management (AMD: AVTransmitterAdapter base) ──────────────────

    bool VideoTransmitterAdapter::RegisterSession(SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto [it, inserted] = m_SessionInitMap.emplace(session, INVALID_INIT_ID);
        if (inserted)
        {
            m_RegisteredSessions.insert(session);
        }
        return inserted;
    }

    void VideoTransmitterAdapter::UnregisterSession(SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_SessionInitMap.erase(session);
        m_RegisteredSessions.erase(session);
    }

    void VideoTransmitterAdapter::UpdateSession(SessionHandle session, InitID initID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto it = m_SessionInitMap.find(session);
        if (it != m_SessionInitMap.end())
        {
            it->second = initID;
        }
    }

    // ── Video data transmission ──────────────────────────────────────────────

    Result VideoTransmitterAdapter::SendVideoInit(
        const char* codec,
        InitID initID,
        const NSize& resolution,
        const NRect& viewport,
        uint32_t bitDepth,
        bool stereoscopic,
        bool foveated,
        const void* initBlock,
        size_t initBlockSize)
    {
        if (!m_Transport || !codec || !initBlock || initBlockSize == 0)
        {
            return Result::INVALID_ARG;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Cache init state for late-joining subscribers
        m_LastCodec.assign(codec);
        m_LastInitID    = initID;
        m_Resolution    = resolution;
        m_Viewport      = viewport;
        m_BitDepth      = bitDepth;
        m_Stereoscopic  = stereoscopic;
        m_Foveated      = foveated;

        m_LastInitBlock.resize(initBlockSize);
        std::memcpy(m_LastInitBlock.data(), initBlock, initBlockSize);

        // Send init to all registered sessions
        Result result = Result::OK;
        for (auto& [session, lastInitID] : m_SessionInitMap)
        {
            Result res = m_Transport->SendVideoInit(
                session, codec, m_StreamID, initID,
                resolution, viewport, bitDepth, stereoscopic, foveated,
                initBlock, initBlockSize);
            if (res == Result::OK)
            {
                lastInitID = initID;
            }
            else
            {
                result = res;
            }
        }

        return result;
    }

    Result VideoTransmitterAdapter::SendVideoFrame(
        const TransmittableVideoFrame& frame,
        util::QoS::VideoOutputStats videoOutputStats)
    {
        if (!m_Transport)
        {
            return Result::INVALID_ARG;
        }

        // AMD pattern: feed QoS with encoder-side stats on every frame
        if (m_QoS)
        {
            m_QoS->AdjustStreamQuality(videoOutputStats);
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // ── Diagnostic: this is the encoder->transport hand-off. If frames are
        // produced but transport->SendVideoFrame is never called, the fault is
        // here (empty session map / initID mismatch / no cached init block).
        {
            static std::atomic<uint64_t> s_advTick{0};
            uint64_t at = s_advTick.fetch_add(1);
            if (at < 12 || (at % 120) == 0)
            {
                size_t sent = 0, mism = 0;
                for (auto& kv : m_SessionInitMap)
                    if (kv.second == m_LastInitID) ++sent; else ++mism;
                std::fprintf(stderr,
                    "[VideoTransmitterAdapter] SendVideoFrame #%llu: sessions=%zu match=%zu mismatch=%zu lastInitID=%lld initBlock=%zu\n",
                    (unsigned long long)(at + 1), m_SessionInitMap.size(), sent, mism,
                    (long long)m_LastInitID, m_LastInitBlock.size());
            }
        }

        // Send frame to all registered sessions that have received the current init.
        //
        // FIX: If a session's lastInitID is INVALID_INIT_ID, it means the session
        // was registered AFTER the encoder initialized but BEFORE SendVideoInit
        // reached it (race condition). In this case, send the cached init block
        // to the session first, then send the frame. Without this fix, frames
        // are silently dropped for late-joining sessions → black screen.
        Result result = Result::OK;
        for (auto& [session, lastInitID] : m_SessionInitMap)
        {
            if (lastInitID != m_LastInitID)
            {
                // Session hasn't received the current init block yet.
                // Send it now if we have a cached init block.
                if (!m_LastInitBlock.empty() && !m_LastCodec.empty())
                {
                    Result initRes = m_Transport->SendVideoInit(
                        session, m_LastCodec.c_str(), m_StreamID, m_LastInitID,
                        m_Resolution, m_Viewport, m_BitDepth, m_Stereoscopic, m_Foveated,
                        m_LastInitBlock.data(), m_LastInitBlock.size());
                    if (initRes == Result::OK)
                    {
                        lastInitID = m_LastInitID;
                    }
                    else
                    {
                        continue; // Skip this session — can't send init
                    }
                }
                else
                {
                    continue; // No init block cached yet — skip
                }
            }

            Result res = m_Transport->SendVideoFrame(session, m_StreamID, frame);
            if (res != Result::OK)
            {
                result = res;
            }
        }

        return result;
    }

    Result VideoTransmitterAdapter::SendInitToSession(SessionHandle session)
    {
        if (!m_Transport)
        {
            return Result::INVALID_ARG;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_LastInitBlock.empty() || m_LastCodec.empty())
        {
            return Result::FAIL;
        }

        Result result = m_Transport->SendVideoInit(
            session, m_LastCodec.c_str(), m_StreamID, m_LastInitID,
            m_Resolution, m_Viewport, m_BitDepth, m_Stereoscopic, m_Foveated,
            m_LastInitBlock.data(), m_LastInitBlock.size());

        if (result == Result::OK)
        {
            m_SessionInitMap[session] = m_LastInitID;
        }

        return result;
    }

} // namespace nsdk::video
