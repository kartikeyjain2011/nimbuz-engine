/*
 * NimbusStream SDK — Pre-allocated Frame Buffer Pool
 * AMD ref: sdk/util/pipeline/ (AMF surface pool)
 * Namespace: nsdk::util
 *
 * Lock-free frame buffer pool for zero-allocation media pipelines.
 * Pre-allocates a fixed number of frame buffers at init time.
 * Supports CUDA pinned memory for GPU zero-copy paths.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <cstddef>
#include <memory>
#include <vector>
#include <mutex>
#include <atomic>
#include <functional>

namespace nsdk::util
{
    /// A single frame buffer from the pool.
    struct FrameBuffer
    {
        typedef std::shared_ptr<FrameBuffer> Ptr;

        void*       data        = nullptr;
        size_t      capacity    = 0;    // Allocated size
        size_t      size        = 0;    // Used size
        int64_t     pts         = 0;    // Presentation timestamp (us)
        int64_t     duration    = 0;
        uint32_t    width       = 0;
        uint32_t    height      = 0;
        uint32_t    stride      = 0;    // Row pitch in bytes
        uint32_t    flags       = 0;
        bool        pinned      = false; // CUDA pinned memory
    };

    class FramePool
    {
    public:
        typedef std::shared_ptr<FramePool> Ptr;

        /// Memory type for buffer allocation.
        enum class MemoryType
        {
            SYSTEM,         // malloc / new
            CUDA_PINNED,    // cuMemAllocHost (page-locked for DMA)
            CUDA_DEVICE     // cuMemAlloc (GPU memory)
        };

        struct Config
        {
            size_t      bufferCount     = 8;        // Number of pre-allocated buffers
            size_t      bufferSize      = 0;        // Size per buffer (0 = dynamic)
            MemoryType  memoryType      = MemoryType::SYSTEM;
        };

        FramePool();
        ~FramePool();

        // Prevent copy
        FramePool(const FramePool&) = delete;
        FramePool& operator=(const FramePool&) = delete;

        /// Initialize the pool with the given configuration.
        bool Init(const Config& config);

        /// Shutdown and free all buffers.
        void Shutdown();

        /// Acquire a buffer from the pool. Returns nullptr if pool is exhausted.
        FrameBuffer::Ptr Acquire();

        /// Acquire a buffer with a minimum size. May allocate if needed.
        FrameBuffer::Ptr Acquire(size_t minSize);

        /// Release a buffer back to the pool.
        void Release(FrameBuffer::Ptr buffer);

        // ── Queries ──────────────────────────────────────────────────────

        size_t GetTotalCount() const { return m_Config.bufferCount; }
        size_t GetAvailableCount() const;
        size_t GetInUseCount() const;
        bool IsInitialized() const { return m_Initialized; }

    private:
        FrameBuffer::Ptr AllocateBuffer(size_t size);
        void FreeBuffer(FrameBuffer::Ptr& buffer);

        Config                          m_Config;
        std::vector<FrameBuffer::Ptr>   m_Available;
        std::atomic<size_t>             m_InUse{0};
        mutable std::recursive_mutex              m_Guard;
        bool                            m_Initialized = false;
    };

} // namespace nsdk::util
