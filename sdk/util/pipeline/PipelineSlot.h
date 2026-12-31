/*
 * NimbusStream SDK — Pipeline Slot Interface
 * AMD ref: sdk/util/pipeline/ (AMF pipeline slot model)
 * Namespace: nsdk::util
 *
 * Abstract producer/consumer slot for the media pipeline.
 * Slots connect to form a directed graph: capture → encode → transport
 * on the server side, and transport → decode → present on the client.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <memory>
#include <functional>
#include <string>
#include <cstdint>

namespace nsdk::util
{
    /// Opaque data buffer passed between pipeline slots.
    struct PipelineData
    {
        typedef std::shared_ptr<PipelineData> Ptr;

        const void* data    = nullptr;
        size_t      size    = 0;
        int64_t     pts     = 0;    // Presentation timestamp (microseconds)
        int64_t     duration = 0;
        uint32_t    flags   = 0;
        void*       userData = nullptr;
    };

    /// Abstract pipeline slot — base for producers and consumers.
    class PipelineSlot
    {
    public:
        typedef std::shared_ptr<PipelineSlot> Ptr;

        /// Slot type for pipeline graph construction.
        enum class Type
        {
            SOURCE,     // Produces data (capture, file reader)
            FILTER,     // Transforms data (encoder, decoder, converter)
            SINK        // Consumes data (transport sender, presenter)
        };

        PipelineSlot(const std::string& name, Type type);
        virtual ~PipelineSlot();

        // Prevent copy
        PipelineSlot(const PipelineSlot&) = delete;
        PipelineSlot& operator=(const PipelineSlot&) = delete;

        // ── Lifecycle ────────────────────────────────────────────────────────

        virtual bool Init() = 0;
        virtual void Terminate() = 0;
        virtual bool IsInitialized() const = 0;

        // ── Data flow ────────────────────────────────────────────────────────

        /// Submit data to this slot for processing.
        virtual bool SubmitInput(PipelineData::Ptr data) = 0;

        /// Query for processed output data.
        virtual bool QueryOutput(PipelineData::Ptr& data) = 0;

        /// Flush all pending data.
        virtual void Flush() = 0;

        // ── Connection ───────────────────────────────────────────────────────

        /// Connect this slot's output to another slot's input.
        void ConnectTo(PipelineSlot::Ptr downstream);

        /// Disconnect from downstream slot.
        void Disconnect();

        /// Get the downstream slot.
        PipelineSlot::Ptr GetDownstream() const { return m_Downstream; }

        // ── Accessors ────────────────────────────────────────────────────────

        const std::string& GetName() const noexcept { return m_Name; }
        Type GetType() const noexcept { return m_Type; }

    protected:
        /// Push data to the downstream slot (if connected).
        bool PushToDownstream(PipelineData::Ptr data);

        std::string         m_Name;
        Type                m_Type;
        PipelineSlot::Ptr   m_Downstream;
    };

} // namespace nsdk::util
