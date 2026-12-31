/*
 * NimbusStream SDK — Audio Transmitter Adapter (Implementation)
 * AMD ref: sdk/audio/AudioTransmitterAdapter.cpp + sdk/util/pipeline/AVTransmitterAdapter.cpp
 * Namespace: nsdk::audio
 *
 * AMD pattern (followed 1:1):
 *   - RegisterSession/UnregisterSession/UpdateSession from AVTransmitterAdapter base
 *   - SendAudioInit: store init block, iterate all registered sessions, send init
 *   - SendAudioBuffer: iterate sessions where initID matches, send buffer
 *   - SendInitToSession: send stored init block to one session
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioTransmitterAdapter.h"

namespace nsdk::audio
{
    TransmitterAdapter::TransmitterAdapter(transport_common::ServerTransport::Ptr transport,
                                            transport_common::StreamID streamID)
        : m_Transport(std::move(transport))
        , m_StreamID(streamID)
    {
    }

    // ── Session management (AMD: AVTransmitterAdapter base) ──────────────────

    bool TransmitterAdapter::RegisterSession(transport_common::SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto [it, inserted] = m_SessionToInitIDMap.emplace(session, transport_common::INVALID_INIT_ID);
        return inserted;
    }

    void TransmitterAdapter::UnregisterSession(transport_common::SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_SessionToInitIDMap.erase(session);
    }

    bool TransmitterAdapter::UpdateSession(transport_common::SessionHandle session, transport_common::InitID initID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto it = m_SessionToInitIDMap.find(session);
        if (it != m_SessionToInitIDMap.end())
        {
            it->second = initID;
            return true;
        }
        return false;
    }

    // ── Audio data transmission ──────────────────────────────────────────────

    transport_common::Result TransmitterAdapter::SendAudioInit(const char* codec, transport_common::InitID initID,
                                                                 uint32_t channels, uint32_t layout, NAudioFormat format,
                                                                 uint32_t samplingRate, const std::vector<uint8_t>& initBlock)
    {
        SessionToInitIDMap sessions;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            sessions = m_SessionToInitIDMap;
            m_Codec = codec;
            m_InitBlock = initBlock;
            m_InitID = initID;
            m_Channels = static_cast<int32_t>(channels);
            m_Layout = static_cast<int32_t>(layout);
            m_Format = format;
            m_SamplingRate = static_cast<int32_t>(samplingRate);
        }

        transport_common::Result result = transport_common::Result::OK;
        for (auto& [session, lastInitID] : sessions)
        {
            transport_common::Result res = SendInitToSession(session);
            if (res != transport_common::Result::OK)
            {
                result = res;
            }
        }

        return result;
    }

    transport_common::Result TransmitterAdapter::SendAudioBuffer(const transport_common::TransmittableAudioBuffer& buf)
    {
        SessionToInitIDMap sessions;
        transport_common::InitID initID;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            sessions = m_SessionToInitIDMap;
            initID = m_InitID;
        }

        transport_common::Result result = transport_common::Result::OK;
        for (auto& [session, lastInitID] : sessions)
        {
            if (lastInitID == initID)
            {
                transport_common::Result res = m_Transport->SendAudioBuffer(session, m_StreamID, buf);
                if (res != transport_common::Result::OK)
                {
                    result = res;
                }
            }
        }

        return result;
    }

    transport_common::Result TransmitterAdapter::SendInitToSession(transport_common::SessionHandle session)
    {
        const void* initBlockData = nullptr;
        size_t initBlockSize = 0;
        transport_common::InitID initID;
        int32_t channels = 0;
        int32_t layout = 0;
        int32_t samplingRate = 0;
        NAudioFormat format = NAudioFormat::UNKNOWN;
        std::string codec;

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (!m_InitBlock.empty())
            {
                initBlockData = m_InitBlock.data();
                initBlockSize = m_InitBlock.size();
            }
            initID = m_InitID;
            channels = m_Channels;
            layout = m_Layout;
            samplingRate = m_SamplingRate;
            format = m_Format;
            codec = m_Codec;
        }

        transport_common::Result result = transport_common::Result::OK;
        if (initID != transport_common::INVALID_INIT_ID)
        {
            result = m_Transport->SendAudioInit(session, codec.c_str(), m_StreamID, initID,
                                                 static_cast<uint32_t>(channels), static_cast<uint32_t>(layout),
                                                 format, static_cast<uint32_t>(samplingRate),
                                                 initBlockData, initBlockSize);
            if (result == transport_common::Result::OK)
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                m_SessionToInitIDMap[session] = initID;
            }
        }

        return result;
    }

} // namespace nsdk::audio
