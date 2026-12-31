/*
 * NimbusStream SDK — QoS Feedback Message Implementation
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/QoS.cpp
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "QoS.h"
#include "transports/transport-nimbus/Channels.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_OBSERVATION_PERIOD = "ObservationPeriod";
    static constexpr const char* TAG_SAMPLE_COUNT = "SampleCount";
    static constexpr const char* TAG_REQUIRED_LATENCY = "RequiredLatency";
    static constexpr const char* TAG_WORST_LATENCY = "WorstLatency";
    static constexpr const char* TAG_LATENCY = "ActualLatency";
    static constexpr const char* TAG_GLITCH_COUNT = "GlitchCount";
    static constexpr const char* TAG_AVG_GLITCH = "AvgGlitch";
    static constexpr const char* TAG_WORST_GLITCH = "WorstGlitch";
    static constexpr const char* TAG_STREAM_ID = "StreamID";

    QoSData::QoSData() :
        Message(uint8_t(VIDEO_OP_CODE::QOS))
    {
    }

    QoSData::QoSData(npts observationPeriod, uint32_t sampleCount, npts actualLatency,
                     npts worstLatency, npts requiredLatency, uint32_t glitchCount,
                     npts avgGlitch, npts worstGlitch, transport_common::StreamID streamID) :
        Message(uint8_t(VIDEO_OP_CODE::QOS)),
        m_ObservationPeriod(observationPeriod),
        m_SampleCount(sampleCount),
        m_ActualLatency(actualLatency),
        m_WorstLatency(worstLatency),
        m_RequiredLatency(requiredLatency),
        m_GlitchCount(glitchCount),
        m_WorstGlitch(worstGlitch),
        m_AvgGlitch(avgGlitch),
        m_streamID(streamID)
    {
        nlohmann::json root;
        root[TAG_OBSERVATION_PERIOD] = observationPeriod;
        root[TAG_SAMPLE_COUNT] = sampleCount;
        root[TAG_REQUIRED_LATENCY] = requiredLatency;
        root[TAG_WORST_LATENCY] = worstLatency;
        root[TAG_LATENCY] = actualLatency;
        root[TAG_GLITCH_COUNT] = glitchCount;
        root[TAG_AVG_GLITCH] = avgGlitch;
        root[TAG_WORST_GLITCH] = worstGlitch;
        if (streamID != transport_common::DEFAULT_STREAM)
        {
            root[TAG_STREAM_ID] = m_streamID;
        }
        m_Data += root.dump();
    }

    bool QoSData::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_SAMPLE_COUNT))        root.at(TAG_SAMPLE_COUNT).get_to(m_SampleCount);
        if (root.contains(TAG_OBSERVATION_PERIOD))   root.at(TAG_OBSERVATION_PERIOD).get_to(m_ObservationPeriod);
        if (root.contains(TAG_LATENCY))              root.at(TAG_LATENCY).get_to(m_ActualLatency);
        if (root.contains(TAG_WORST_LATENCY))        root.at(TAG_WORST_LATENCY).get_to(m_WorstLatency);
        if (root.contains(TAG_REQUIRED_LATENCY))     root.at(TAG_REQUIRED_LATENCY).get_to(m_RequiredLatency);
        if (root.contains(TAG_GLITCH_COUNT))         root.at(TAG_GLITCH_COUNT).get_to(m_GlitchCount);
        if (root.contains(TAG_WORST_GLITCH))         root.at(TAG_WORST_GLITCH).get_to(m_WorstGlitch);
        if (root.contains(TAG_AVG_GLITCH))           root.at(TAG_AVG_GLITCH).get_to(m_AvgGlitch);

        if (root.contains(TAG_STREAM_ID))
            root.at(TAG_STREAM_ID).get_to(m_streamID);
        else
            m_streamID = transport_common::DEFAULT_STREAM;

        return true;
    }

} // namespace nsdk::transport_nimbus
