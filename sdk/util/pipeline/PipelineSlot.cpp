/*
 * NimbusStream SDK — Pipeline Slot (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "PipelineSlot.h"

namespace nsdk::util
{
    PipelineSlot::PipelineSlot(const std::string& name, Type type)
        : m_Name(name)
        , m_Type(type)
    {
    }

    PipelineSlot::~PipelineSlot() = default;

    void PipelineSlot::ConnectTo(PipelineSlot::Ptr downstream)
    {
        m_Downstream = std::move(downstream);
    }

    void PipelineSlot::Disconnect()
    {
        m_Downstream.reset();
    }

    bool PipelineSlot::PushToDownstream(PipelineData::Ptr data)
    {
        if (m_Downstream && data)
        {
            return m_Downstream->SubmitInput(std::move(data));
        }
        return false;
    }

} // namespace nsdk::util
