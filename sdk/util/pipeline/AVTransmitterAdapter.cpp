/*
 * NimbusStream SDK — AV Transmitter Adapter (Implementation)
 * AMD ref: ssdk::util::AVTransmitterAdapter (sdk/util/pipeline/AVTransmitterAdapter.cpp)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AVTransmitterAdapter.h"

#include <cstring>

namespace nsdk::util
{
    AVTransmitterAdapter::AVTransmitterAdapter(transport_common::ServerTransport::Ptr transport,
                                               transport_common::StreamID streamID)
        : m_Transport(std::move(transport))
        , m_StreamID(streamID)
    {
    }

    bool AVTransmitterAdapter::RegisterSession(transport_common::SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto found = m_SessionToInitIDMap.find(session);
        if (found == m_SessionToInitIDMap.end())
        {
            m_SessionToInitIDMap.insert({ session, transport_common::INVALID_INIT_ID });
            return true;
        }
        return false;
    }

    void AVTransmitterAdapter::UnregisterSession(transport_common::SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_SessionToInitIDMap.erase(session);
    }

    bool AVTransmitterAdapter::UpdateSession(transport_common::SessionHandle session,
                                             transport_common::InitID initID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        auto found = m_SessionToInitIDMap.find(session);
        if (found != m_SessionToInitIDMap.end())
        {
            found->second = initID;
            return true;
        }
        return false;
    }

    void AVTransmitterAdapter::SetInitBlock(const std::string& codec,
                                            const void* initBlockData, size_t initBlockSize,
                                            transport_common::InitID initID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Codec = codec;
        m_InitID = initID;

        if (initBlockData != nullptr && initBlockSize > 0)
        {
            m_InitBlock.resize(initBlockSize);
            std::memcpy(m_InitBlock.data(), initBlockData, initBlockSize);
        }
        else
        {
            m_InitBlock.clear();
        }
    }

} // namespace nsdk::util
