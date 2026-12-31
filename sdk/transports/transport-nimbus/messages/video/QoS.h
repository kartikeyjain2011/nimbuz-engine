/*
 * NimbusStream SDK — QoS Feedback Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/QoS.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "transports/transport-nimbus/messages/Message.h"
#include "transports/transport-common/Transport.h"

namespace nsdk::transport_nimbus
{
    class QoSData : public Message
    {
    public:
        QoSData();
        QoSData(npts observationPeriod, uint32_t sampleCount, npts actualLatency, npts worstLatency,
                npts requiredLatency, uint32_t glitchCount, npts avgGlitch, npts worstGlitch,
                transport_common::StreamID streamID = transport_common::DEFAULT_STREAM);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline npts GetObservationPeriod() const noexcept { return m_ObservationPeriod; }
        inline npts GetActualLatency() const noexcept { return m_ActualLatency; }
        inline npts GetWorstLatency() const noexcept { return m_WorstLatency; }
        inline npts GetRequiredLatency() const noexcept { return m_RequiredLatency; }
        inline npts GetWorstGlitch() const noexcept { return m_WorstGlitch; }
        inline npts GetAvgGlitch() const noexcept { return m_AvgGlitch; }
        inline uint32_t GetGlitchCount() const noexcept { return m_GlitchCount; }
        inline uint32_t GetSampleCount() const noexcept { return m_SampleCount; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_streamID; }

    private:
        npts        m_ObservationPeriod = 0;
        npts        m_ActualLatency = 0;
        npts        m_WorstLatency = 0;
        npts        m_RequiredLatency = 0;
        npts        m_WorstGlitch = 0;
        npts        m_AvgGlitch = 0;
        uint32_t    m_SampleCount = 0;
        uint32_t    m_GlitchCount = 0;
        transport_common::StreamID m_streamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus
