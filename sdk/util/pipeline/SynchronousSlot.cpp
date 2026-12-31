/*
 * NimbusStream SDK — Synchronous Pipeline Slot (Implementation)
 * AMD ref: ssdk::util::SynchronousSlot (sdk/util/pipeline/SynchronousSlot.cpp)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "SynchronousSlot.h"

#include <thread>
#include <chrono>

namespace nsdk::util
{
    SynchronousSlot::SynchronousSlot(const std::string& name,
                                     PipelineSlot::Ptr component,
                                     PipelineSlot::Ptr nextSlot,
                                     int maxSubmissionAttempts,
                                     int maxQueryOutputAttempts)
        : PipelineSlot(name, Type::FILTER)
        , m_Component(std::move(component))
        , m_NextSlot(std::move(nextSlot))
        , m_MaxSubmissionAttempts(maxSubmissionAttempts)
        , m_MaxQueryOutputAttempts(maxQueryOutputAttempts)
    {
    }

    SynchronousSlot::~SynchronousSlot()
    {
        Stop();
    }

    bool SynchronousSlot::Init()
    {
        return (m_Component != nullptr && m_NextSlot != nullptr);
    }

    void SynchronousSlot::Terminate()
    {
        Stop();
    }

    bool SynchronousSlot::IsInitialized() const
    {
        return (m_Component != nullptr && m_NextSlot != nullptr && !IsTerminated());
    }

    bool SynchronousSlot::SubmitInput(PipelineData::Ptr data)
    {
        if (m_Component == nullptr || m_NextSlot == nullptr || data == nullptr)
        {
            return false;
        }

        bool inputSubmitted = false;
        bool queryOutput    = false;
        bool outputProduced = false;
        bool exitLoop       = false;
        int submitInputAttempts  = 0;
        int queryOutputAttempts  = 0;

        do
        {
            if (IsTerminated())
            {
                exitLoop = true;
                break;
            }

            // ── Phase 1: Submit input to the component ───────────────────
            if (!exitLoop && !inputSubmitted)
            {
                bool accepted = m_Component->SubmitInput(data);
                if (accepted)
                {
                    inputSubmitted = true;
                    queryOutput = true;
                    exitLoop = false;
                }
                else
                {
                    // Component rejected input (input full) — drain output and retry
                    queryOutput = true;
                    exitLoop = false;
                    ++submitInputAttempts;
                }
            }

            // ── Phase 2: Query output from the component ─────────────────
            if (!exitLoop && queryOutput)
            {
                if (IsTerminated())
                {
                    exitLoop = true;
                    break;
                }

                do
                {
                    PipelineData::Ptr output;
                    bool hasOutput = m_Component->QueryOutput(output);
                    if (hasOutput && output != nullptr)
                    {
                        outputProduced = true;
                        exitLoop = inputSubmitted;

                        // Push output to the next slot in the pipeline
                        bool pushed = m_NextSlot->SubmitInput(std::move(output));
                        if (!pushed)
                        {
                            exitLoop = true;
                            break;
                        }
                    }
                    else
                    {
                        // No output yet — sleep 1ms and retry (matches AMD's amf_sleep(1))
                        ++queryOutputAttempts;
                        if (!outputProduced)
                        {
                            std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        }
                    }
                } while (!outputProduced && queryOutputAttempts < m_MaxQueryOutputAttempts);
            }

        } while (!exitLoop
                 && submitInputAttempts < m_MaxSubmissionAttempts
                 && queryOutputAttempts < m_MaxQueryOutputAttempts);

        return inputSubmitted && outputProduced;
    }

    bool SynchronousSlot::QueryOutput(PipelineData::Ptr& /*data*/)
    {
        // Synchronous slot handles output internally in SubmitInput.
        // External callers should not call QueryOutput directly.
        return false;
    }

    void SynchronousSlot::Flush()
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

    void SynchronousSlot::Start()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Terminated = false;
        if (m_NextSlot)
        {
            // Propagate start down the pipeline chain
        }
    }

    void SynchronousSlot::Stop()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Terminated = true;
    }

    bool SynchronousSlot::IsTerminated() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Terminated;
    }

} // namespace nsdk::util
