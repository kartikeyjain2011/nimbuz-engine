/*
 * NimbusStream SDK — Audio Data Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/audio/AudioData.h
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
#include <string>

namespace nsdk::transport_nimbus
{
    class AudioData : public Message
    {
    public:
        AudioData();
        AudioData(npts pts, npts duration, uint32_t size, int64_t sequenceNumber,
                  bool discontinuity, transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline npts GetPts() const noexcept { return m_Pts; }
        inline npts GetDuration() const noexcept { return m_Duration; }
        inline uint32_t GetSize() const noexcept { return m_Size; }
        inline bool IsSizePresent() const noexcept { return m_SizePresent; }
        inline bool GetDiscontinuity() const noexcept { return m_bDiscontinuity; }
        inline int64_t GetSequenceNumber() const noexcept { return m_SequenceNumber; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_streamID; }

    private:
        npts        m_Pts = 0;
        npts        m_Duration = 0;
        uint32_t    m_Size = 0;
        bool        m_SizePresent = false;
        bool        m_bDiscontinuity = false;
        int64_t     m_SequenceNumber = 0;
        transport_common::StreamID m_streamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus
