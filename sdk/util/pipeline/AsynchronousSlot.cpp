/*
 * NimbusStream SDK — Asynchronous Pipeline Slot (Implementation)
 * AMD ref: ssdk::util::AsynchronousSlot (sdk/util/pipeline/AsynchronousSlot.cpp)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AsynchronousSlot.h"

#include <chrono>

namespace nsdk::util
{
    AsynchronousSlot::AsynchronousSlot(const std::string& name,
                                       PipelineSlot::Ptr component,
                                       PipelineSlot::Ptr nextSlot,
                                       int maxSubmissionAttempts)
        : PipelineSlot(name, Type::FILTER)
        , m_Component(std::move(component))
        , m_NextSlot(std::move(nextSlot))
        , m_MaxSubmissionAttempts(maxSubmissionAttempts)
    {
    }

    AsynchronousSlot::~AsynchronousSlot()
    {
        Stop();
    }

    bool AsynchronousSlot::Init()
    {
        return (m_Component != nullptr && m_NextSlot != nullptr);
    }

    void AsynchronousSlot::Terminate()
    {
        Stop();
    }

    bool AsynchronousSlot::IsInitialized() const
    {
        return (m_Component != nullptr && m_NextSlot != nullptr && !m_Terminated.load());
    }

    bool AsynchronousSlot::SubmitInput(PipelineData::Ptr data)
    {
        if (m_Component == nullptr || data == nullptr)
        {
            return false;
        }

        bool resubmit = false;
        int resubmitCount = 0;

        do
        {
            if (IsTerminated())
            {
                return false;
            }

            bool accepted = m_Component->SubmitInput(data);
            if (accepted)
            {
                // Input accepted — return immediately.
                // The pump thread will handle output.
                return true;
            }
            else
            {
                // Component rejected input (input full) — retry after 1ms
                resubmit = true;
                ++resubmitCount;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }

        } while (resubmit && resubmitCount < m_MaxSubmissionAttempts);

        return false;
    }

    bool AsynchronousSlot::QueryOutput(PipelineData::Ptr& /*data*/)
    {
        // Output is handled by the pump thread internally.
        return false;
    }

    void AsynchronousSlot::Flush()
    {
        if (m_Component)
        {
            m_Component->Flush();
        }
        if (m_NextSlot)
        {
            m_NextSlot->Flush();
        }
    }

    void AsynchronousSlot::Start()
    {
        m_Terminated.store(false);
        m_StopRequested.store(false);

        // Start the output pump thread if not already running
        if (!m_PumpThread.joinable())
        {
            m_PumpThread = std::thread(&AsynchronousSlot::OutPumpRun, this);
        }
    }

    void AsynchronousSlot::Stop()
    {
        // Request the pump thread to stop
        m_StopRequested.store(true);

        if (m_PumpThread.joinable())
        {
            m_PumpThread.join();
        }

        m_Terminated.store(true);
    }

    bool AsynchronousSlot::IsTerminated() const noexcept
    {
        return m_Terminated.load();
    }

    void AsynchronousSlot::PollForOutput()
    {
        if (m_Component == nullptr)
        {
            return;
        }

        PipelineData::Ptr output;
        bool hasOutput = m_Component->QueryOutput(output);

        if (hasOutput && output != nullptr)
        {
            // Got output — pass it to the next slot down the pipeline
            if (m_NextSlot != nullptr)
            {
                m_NextSlot->SubmitInput(std::move(output));
            }
        }
        else
        {
            // No output — sleep 1ms to avoid burning CPU cycles
            // (matches AMD's amf_sleep(1) pattern)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void AsynchronousSlot::OutPumpRun()
    {
        while (!m_StopRequested.load())
        {
            PollForOutput();
        }
    }

} // namespace nsdk::util
