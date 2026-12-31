/*
 * NimbusStream SDK — Synchronous Pipeline Slot
 * AMD ref: ssdk::util::SynchronousSlot (sdk/util/pipeline/SynchronousSlot.h)
 * Namespace: nsdk::util
 *
 * A pipeline slot that processes data synchronously. When SubmitInput
 * is called, it blocks until the component processes the data and
 * produces output, then pushes output to the next slot. Has retry
 * logic with configurable max attempts for both submit and query.
 *
 * Key pattern: submit input → poll for output → push to next slot,
 * all in the same call.
 *
 * AMD mapping:
 *   amf::AMFComponent     → PipelineSlot (our base)
 *   amf::AMFData           → PipelineData
 *   amf::AMFCriticalSection → std::recursive_mutex
 *   amf::AMFLock            → std::lock_guard
 *   AMF_RESULT              → bool / int return codes
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "PipelineSlot.h"

#include <mutex>
#include <atomic>

namespace nsdk::util
{
    class SynchronousSlot : public PipelineSlot
    {
    public:
        typedef std::shared_ptr<SynchronousSlot> Ptr;

        /// Default retry limits matching AMD's SynchronousSlot defaults.
        static constexpr int MAX_SUBMIT_INPUT_ATTEMPTS  = 100;
        static constexpr int MAX_QUERY_OUTPUT_ATTEMPTS  = 100;

        /// Submit result codes (maps AMD's AMF_RESULT subset).
        enum class SubmitResult
        {
            OK              = 0,    // Input accepted, output produced
            NEED_MORE_INPUT = 1,    // Component needs more input before producing output
            INPUT_FULL      = 2,    // Component's input queue is full — retry after draining
            FAIL            = -1,   // Unrecoverable error
            TERMINATED      = -2    // Slot has been stopped
        };

        SynchronousSlot(const std::string& name,
                        PipelineSlot::Ptr component,
                        PipelineSlot::Ptr nextSlot,
                        int maxSubmissionAttempts = MAX_SUBMIT_INPUT_ATTEMPTS,
                        int maxQueryOutputAttempts = MAX_QUERY_OUTPUT_ATTEMPTS);
        virtual ~SynchronousSlot();

        // ── PipelineSlot overrides ───────────────────────────────────────

        bool Init() override;
        void Terminate() override;
        bool IsInitialized() const override;

        /// Synchronous submit: blocks until input is processed and output
        /// is pushed to the next slot. Retries on BUSY/INPUT_FULL.
        bool SubmitInput(PipelineData::Ptr data) override;

        bool QueryOutput(PipelineData::Ptr& data) override;
        void Flush() override;

        // ── Lifecycle ────────────────────────────────────────────────────

        void Start();
        void Stop();

    private:
        bool IsTerminated() const noexcept;

    protected:
        mutable std::recursive_mutex      m_Guard;
        PipelineSlot::Ptr       m_Component;    // The processing component
        PipelineSlot::Ptr       m_NextSlot;     // Downstream slot
        int                     m_MaxSubmissionAttempts  = MAX_SUBMIT_INPUT_ATTEMPTS;
        int                     m_MaxQueryOutputAttempts = MAX_QUERY_OUTPUT_ATTEMPTS;
        bool                    m_Terminated            = false;
    };

} // namespace nsdk::util
