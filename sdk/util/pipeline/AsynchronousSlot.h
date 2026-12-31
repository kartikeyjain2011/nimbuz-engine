/*
 * NimbusStream SDK — Asynchronous Pipeline Slot
 * AMD ref: ssdk::util::AsynchronousSlot (sdk/util/pipeline/AsynchronousSlot.h)
 * Namespace: nsdk::util
 *
 * A pipeline slot that processes data asynchronously. SubmitInput
 * returns immediately after the component accepts input. A separate
 * output pump thread continuously polls for output and pushes it
 * downstream. Has Start()/Stop() to manage the pump thread.
 *
 * AMD mapping:
 *   amf::AMFThread          → std::thread
 *   amf::AMFCriticalSection → std::recursive_mutex
 *   amf::AMFLock            → std::lock_guard
 *   amf_sleep(1)            → std::this_thread::sleep_for(1ms)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "PipelineSlot.h"

#include <mutex>
#include <atomic>
#include <thread>

namespace nsdk::util
{
    class AsynchronousSlot : public PipelineSlot
    {
    public:
        typedef std::shared_ptr<AsynchronousSlot> Ptr;

        /// Default retry limit for input submission.
        static constexpr int MAX_SUBMIT_INPUT_ATTEMPTS = 100;

        AsynchronousSlot(const std::string& name,
                         PipelineSlot::Ptr component,
                         PipelineSlot::Ptr nextSlot,
                         int maxSubmissionAttempts = MAX_SUBMIT_INPUT_ATTEMPTS);
        virtual ~AsynchronousSlot();

        // ── PipelineSlot overrides ───────────────────────────────────────

        bool Init() override;
        void Terminate() override;
        bool IsInitialized() const override;

        /// Asynchronous submit: returns immediately after the component
        /// accepts input. Retries on INPUT_FULL with 1ms sleep.
        bool SubmitInput(PipelineData::Ptr data) override;

        bool QueryOutput(PipelineData::Ptr& data) override;
        void Flush() override;

        // ── Lifecycle ────────────────────────────────────────────────────

        /// Start the output pump thread and propagate to downstream slots.
        void Start();

        /// Stop the output pump thread and propagate to downstream slots.
        void Stop();

    private:
        bool IsTerminated() const noexcept;

        /// Called by the pump thread to poll for output and push downstream.
        void PollForOutput();

        /// Output pump thread entry point.
        void OutPumpRun();

    protected:
        mutable std::recursive_mutex      m_Guard;
        PipelineSlot::Ptr       m_Component;    // The processing component
        PipelineSlot::Ptr       m_NextSlot;     // Downstream slot
        int                     m_MaxSubmissionAttempts = MAX_SUBMIT_INPUT_ATTEMPTS;
        std::atomic<bool>       m_Terminated{false};
        std::atomic<bool>       m_StopRequested{false};
        std::thread             m_PumpThread;
    };

} // namespace nsdk::util
