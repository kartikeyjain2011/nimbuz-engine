/*
 * NimbusStream SDK — Pre-allocated Frame Buffer Pool (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "FramePool.h"

#include <cstdlib>
#include <cstring>

namespace nsdk::util
{
    FramePool::FramePool() = default;

    FramePool::~FramePool()
    {
        Shutdown();
    }

    bool FramePool::Init(const Config& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized) return false;

        m_Config = config;
        m_Available.reserve(config.bufferCount);

        for (size_t i = 0; i < config.bufferCount; ++i)
        {
            auto buf = AllocateBuffer(config.bufferSize);
            if (!buf) return false;
            m_Available.push_back(std::move(buf));
        }

        m_Initialized = true;
        return true;
    }

    void FramePool::Shutdown()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        for (auto& buf : m_Available)
        {
            FreeBuffer(buf);
        }
        m_Available.clear();
        m_InUse.store(0);
        m_Initialized = false;
    }

    FrameBuffer::Ptr FramePool::Acquire()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Available.empty())
        {
            return nullptr;
        }

        auto buf = std::move(m_Available.back());
        m_Available.pop_back();
        buf->size = 0;
        buf->pts = 0;
        buf->duration = 0;
        buf->flags = 0;
        m_InUse.fetch_add(1);
        return buf;
    }

    FrameBuffer::Ptr FramePool::Acquire(size_t minSize)
    {
        auto buf = Acquire();
        if (!buf)
        {
            // Pool exhausted — allocate a new buffer dynamically
            buf = AllocateBuffer(minSize);
            if (buf) m_InUse.fetch_add(1);
            return buf;
        }

        // If the buffer is too small, reallocate
        if (buf->capacity < minSize)
        {
            FreeBuffer(buf);
            buf = AllocateBuffer(minSize);
        }

        return buf;
    }

    void FramePool::Release(FrameBuffer::Ptr buffer)
    {
        if (!buffer) return;

        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        buffer->size = 0;
        buffer->pts = 0;
        buffer->duration = 0;
        buffer->flags = 0;
        m_Available.push_back(std::move(buffer));
        m_InUse.fetch_sub(1);
    }

    size_t FramePool::GetAvailableCount() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Available.size();
    }

    size_t FramePool::GetInUseCount() const
    {
        return m_InUse.load();
    }

    FrameBuffer::Ptr FramePool::AllocateBuffer(size_t size)
    {
        auto buf = std::make_shared<FrameBuffer>();
        buf->capacity = size;

        if (size == 0)
        {
            buf->data = nullptr;
            return buf;
        }

        switch (m_Config.memoryType)
        {
        case MemoryType::SYSTEM:
            buf->data = std::malloc(size);
            if (buf->data) std::memset(buf->data, 0, size);
            buf->pinned = false;
            break;

        case MemoryType::CUDA_PINNED:
            // CUDA pinned memory: cuMemAllocHost
            // For now, fall back to system memory.
            // When CUDA is linked, replace with:
            //   cuMemAllocHost(&buf->data, size);
            buf->data = std::malloc(size);
            if (buf->data) std::memset(buf->data, 0, size);
            buf->pinned = true;
            break;

        case MemoryType::CUDA_DEVICE:
            // CUDA device memory: cuMemAlloc
            // Requires CUDA context. For now, placeholder.
            //   cuMemAlloc(reinterpret_cast<CUdeviceptr*>(&buf->data), size);
            buf->data = nullptr;
            buf->capacity = 0;
            break;
        }

        if (!buf->data && size > 0 && m_Config.memoryType != MemoryType::CUDA_DEVICE)
        {
            return nullptr;
        }

        return buf;
    }

    void FramePool::FreeBuffer(FrameBuffer::Ptr& buffer)
    {
        if (!buffer || !buffer->data) return;

        switch (m_Config.memoryType)
        {
        case MemoryType::SYSTEM:
        case MemoryType::CUDA_PINNED:
            // For CUDA_PINNED, replace with cuMemFreeHost when CUDA is linked
            std::free(buffer->data);
            break;

        case MemoryType::CUDA_DEVICE:
            // cuMemFree(reinterpret_cast<CUdeviceptr>(buffer->data));
            break;
        }

        buffer->data = nullptr;
        buffer->capacity = 0;
    }

} // namespace nsdk::util
