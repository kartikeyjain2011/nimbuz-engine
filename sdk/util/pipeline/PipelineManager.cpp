/*
 * NimbusStream SDK — Pipeline Manager (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "PipelineManager.h"

#include <algorithm>

namespace nsdk::util
{
    PipelineManager::PipelineManager() = default;

    PipelineManager::~PipelineManager()
    {
        Stop();
    }

    void PipelineManager::AddSlot(PipelineSlot::Ptr slot)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Slots.push_back(std::move(slot));
    }

    bool PipelineManager::Connect(const std::string& sourceName, const std::string& destName)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        auto source = GetSlot(sourceName);
        auto dest = GetSlot(destName);

        if (!source || !dest) return false;

        source->ConnectTo(dest);
        return true;
    }

    PipelineSlot::Ptr PipelineManager::GetSlot(const std::string& name) const
    {
        for (const auto& slot : m_Slots)
        {
            if (slot->GetName() == name)
            {
                return slot;
            }
        }
        return nullptr;
    }

    bool PipelineManager::Init()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Initialize sources first, then filters, then sinks
        auto sortedSlots = m_Slots;
        std::sort(sortedSlots.begin(), sortedSlots.end(),
            [](const PipelineSlot::Ptr& a, const PipelineSlot::Ptr& b) {
                return static_cast<int>(a->GetType()) < static_cast<int>(b->GetType());
            });

        for (auto& slot : sortedSlots)
        {
            if (!slot->Init())
            {
                // Rollback: terminate already-initialized slots
                for (auto& s : sortedSlots)
                {
                    if (s == slot) break;
                    s->Terminate();
                }
                return false;
            }
        }

        return true;
    }

    bool PipelineManager::Start()
    {
        if (m_Running.load()) return false;

        if (!Init()) return false;

        m_Running.store(true);
        return true;
    }

    void PipelineManager::Stop()
    {
        m_Running.store(false);

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Slots.empty()) return;

        // Terminate in reverse order (sinks first, then filters, then sources)
        auto sortedSlots = m_Slots;
        std::sort(sortedSlots.begin(), sortedSlots.end(),
            [](const PipelineSlot::Ptr& a, const PipelineSlot::Ptr& b) {
                return static_cast<int>(a->GetType()) > static_cast<int>(b->GetType());
            });

        for (auto& slot : sortedSlots)
        {
            slot->Flush();
            slot->Terminate();
        }
    }

    void PipelineManager::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        for (auto& slot : m_Slots)
        {
            slot->Flush();
        }
    }

    size_t PipelineManager::GetSlotCount() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Slots.size();
    }

} // namespace nsdk::util
