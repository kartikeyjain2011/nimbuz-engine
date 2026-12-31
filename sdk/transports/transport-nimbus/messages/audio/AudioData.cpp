/*
 * NimbusStream SDK — Audio Data Message
 * AMD ref: messages/audio/AudioData.cpp (86 lines)
 * Namespace: nsdk::transport_nimbus
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioData.h"
#include "../../Channels.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_AUDIO_TIMESTAMP    = "PTS";
    static constexpr const char* TAG_AUDIO_DURATION     = "Duration";
    static constexpr const char* TAG_AUDIO_PACKET_SIZE  = "size";
    static constexpr const char* TAG_AUDIO_SEQUENCE_NUM = "idx";
    static constexpr const char* TAG_DISCONTINUITY      = "discontinuity";
    static constexpr const char* TAG_STREAM_ID          = "StreamID";

    AudioData::AudioData()
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::DATA))
    {
    }

    AudioData::AudioData(
        npts pts, npts duration, uint32_t size,
        int64_t sequenceNumber, bool discontinuity,
        transport_common::StreamID streamID)
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::DATA))
        , m_Pts(pts), m_Duration(duration), m_Size(size)
        , m_SizePresent(true), m_bDiscontinuity(discontinuity)
        , m_SequenceNumber(sequenceNumber), m_streamID(streamID)
    {
        nlohmann::json root;
        root[TAG_AUDIO_TIMESTAMP] = m_Pts;
        if (duration > 0)
            root[TAG_AUDIO_DURATION] = duration;
        root[TAG_AUDIO_PACKET_SIZE] = m_Size;
        root[TAG_AUDIO_SEQUENCE_NUM] = m_SequenceNumber;
        if (m_bDiscontinuity)
            root[TAG_DISCONTINUITY] = m_bDiscontinuity;
        if (streamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_streamID;

        m_Data += root.dump();
    }

    bool AudioData::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_AUDIO_TIMESTAMP))
            m_Pts = root[TAG_AUDIO_TIMESTAMP].get<npts>();
        if (root.contains(TAG_AUDIO_DURATION))
            m_Duration = root[TAG_AUDIO_DURATION].get<npts>();
        if (root.contains(TAG_AUDIO_SEQUENCE_NUM))
            m_SequenceNumber = root[TAG_AUDIO_SEQUENCE_NUM].get<int64_t>();
        m_SizePresent = root.contains(TAG_AUDIO_PACKET_SIZE);
        if (m_SizePresent)
            m_Size = root[TAG_AUDIO_PACKET_SIZE].get<uint32_t>();
        if (root.contains(TAG_DISCONTINUITY))
            m_bDiscontinuity = root[TAG_DISCONTINUITY].get<bool>();
        if (root.contains(TAG_STREAM_ID))
            m_streamID = root[TAG_STREAM_ID].get<transport_common::StreamID>();
        else
            m_streamID = transport_common::DEFAULT_STREAM;
        return true;
    }

} // namespace nsdk::transport_nimbus
