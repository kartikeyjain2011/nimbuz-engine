/*
 * NimbusStream SDK — Pipeline Manager
 * AMD ref: sdk/util/pipeline/ (AMF pipeline graph)
 * Namespace: nsdk::util
 *
 * Manages the pipeline graph: builds slot chains, starts/stops
 * processing threads, and handles teardown ordering.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "PipelineSlot.h"

#include <vector>
#include <string>
#include <mutex>
#include <atomic>
#include <thread>

namespace nsdk::util
{
    class PipelineManager
    {
    public:
        typedef std::shared_ptr<PipelineManager> Ptr;

        PipelineManager();
        ~PipelineManager();

        // Prevent copy
        PipelineManager(const PipelineManager&) = delete;
        PipelineManager& operator=(const PipelineManager&) = delete;

        // ── Graph construction ───────────────────────────────────────────────

        /// Add a slot to the pipeline.
        void AddSlot(PipelineSlot::Ptr slot);

        /// Connect two slots by name: source → destination.
        bool Connect(const std::string& sourceName, const std::string& destName);

        /// Get a slot by name.
        PipelineSlot::Ptr GetSlot(const std::string& name) const;

        // ── Lifecycle ────────────────────────────────────────────────────────

        /// Initialize all slots in dependency order (sources first).
        bool Init();

        /// Start processing (launches pump threads for each slot chain).
        bool Start();

        /// Stop processing and terminate all slots.
        void Stop();

        /// Flush all slots.
        void Flush();

        /// Check if the pipeline is running.
        bool IsRunning() const noexcept { return m_Running.load(); }

        // ── Queries ──────────────────────────────────────────────────────────

        size_t GetSlotCount() const;

    private:
        std::vector<PipelineSlot::Ptr>  m_Slots;
        std::atomic<bool>               m_Running{false};
        mutable std::recursive_mutex              m_Guard;
    };

} // namespace nsdk::util
