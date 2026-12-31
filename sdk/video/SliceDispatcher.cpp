/*
 * NimbusStream SDK — Priority-Weighted NVENC Slice Dispatcher (Implementation)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "SliceDispatcher.h"
#include "../transports/transport-nimbus/NLog.h"

#include <algorithm>
#include <cstring>

namespace { static constexpr const char* LOG_TAG = "SliceDispatch"; }

namespace nsdk::video
{

SliceDispatcher::SliceDispatcher() = default;
SliceDispatcher::~SliceDispatcher() { Terminate(); }

bool SliceDispatcher::Init(uint32_t sliceCount, uint32_t frameWidth, uint32_t frameHeight)
{
    std::lock_guard<std::mutex> lock(m_Guard);

    if (sliceCount < 1 || sliceCount > 8) {
        NLog::Error(LOG_TAG, "Invalid slice count: %u (must be 1-8)", sliceCount);
        return false;
    }

    // NVENC requires slice height to be MB-aligned (16px for H.264, 32px for HEVC)
    // Round slice height up to nearest 16px boundary
    uint32_t rawSliceHeight = frameHeight / sliceCount;
    m_SliceHeight = ((rawSliceHeight + 15) / 16) * 16;

    // Adjust last slice to cover remainder
    m_SliceCount = sliceCount;
    m_FrameWidth = frameWidth;
    m_FrameHeight = frameHeight;

    // Default priority regions: center 40% is HIGH, top/bottom 30% each is NORMAL
    if (m_PriorityRegions.empty()) {
        m_PriorityRegions = {
            { 0.0f, 0.15f, SlicePriority::LOW },       // Top 15% (sky/ceiling)
            { 0.15f, 0.30f, SlicePriority::NORMAL },    // Upper area
            { 0.30f, 0.70f, SlicePriority::HIGH },      // Center 40% (action area)
            { 0.70f, 0.85f, SlicePriority::NORMAL },    // Lower area
            { 0.85f, 1.0f, SlicePriority::LOW },        // Bottom 15% (ground/HUD)
        };
    }

    // Build slice descriptors
    m_Descriptors.clear();
    m_Descriptors.reserve(sliceCount);

    for (uint32_t i = 0; i < sliceCount; i++) {
        SliceDescriptor desc;
        desc.sliceIndex = i;
        desc.totalSlices = sliceCount;
        desc.yOffset = i * m_SliceHeight;
        desc.height = (i == sliceCount - 1)
            ? (frameHeight - desc.yOffset)  // Last slice gets remainder
            : m_SliceHeight;
        desc.priority = GetSlicePriority(i);

        // QP delta: CRITICAL=-4, HIGH=-2, NORMAL=0, LOW=+2
        switch (desc.priority) {
            case SlicePriority::CRITICAL: desc.qpDelta = -4; break;
            case SlicePriority::HIGH:     desc.qpDelta = -2; break;
            case SlicePriority::NORMAL:   desc.qpDelta = 0;  break;
            case SlicePriority::LOW:      desc.qpDelta = 2;  break;
        }

        m_Descriptors.push_back(desc);
    }

    // Build dispatch order: sort by priority (lower enum = higher priority), then index
    m_DispatchOrder.clear();
    m_DispatchOrder.reserve(sliceCount);
    for (uint32_t i = 0; i < sliceCount; i++) {
        m_DispatchOrder.push_back(i);
    }
    std::sort(m_DispatchOrder.begin(), m_DispatchOrder.end(),
        [this](uint32_t a, uint32_t b) {
            if (m_Descriptors[a].priority != m_Descriptors[b].priority)
                return static_cast<uint8_t>(m_Descriptors[a].priority) <
                       static_cast<uint8_t>(m_Descriptors[b].priority);
            return a < b;
        });

    NLog::Info(LOG_TAG, "Initialized: %u slices, %ux%u, sliceHeight=%u",
               sliceCount, frameWidth, frameHeight, m_SliceHeight);
    return true;
}

void SliceDispatcher::Terminate()
{
    std::lock_guard<std::mutex> lock(m_Guard);
    m_Enabled.store(false);
    m_Descriptors.clear();
    m_DispatchOrder.clear();
    m_PriorityRegions.clear();
    m_DispatchCb = nullptr;
}

void SliceDispatcher::SetDispatchCallback(SliceDispatchCallback cb)
{
    std::lock_guard<std::mutex> lock(m_Guard);
    m_DispatchCb = std::move(cb);
}

void SliceDispatcher::SetPriorityRegions(const std::vector<PriorityRegion>& regions)
{
    std::lock_guard<std::mutex> lock(m_Guard);
    m_PriorityRegions = regions;

    // Rebuild descriptors with new priorities
    for (auto& desc : m_Descriptors) {
        desc.priority = GetSlicePriority(desc.sliceIndex);
        switch (desc.priority) {
            case SlicePriority::CRITICAL: desc.qpDelta = -4; break;
            case SlicePriority::HIGH:     desc.qpDelta = -2; break;
            case SlicePriority::NORMAL:   desc.qpDelta = 0;  break;
            case SlicePriority::LOW:      desc.qpDelta = 2;  break;
        }
    }

    // Rebuild dispatch order
    std::sort(m_DispatchOrder.begin(), m_DispatchOrder.end(),
        [this](uint32_t a, uint32_t b) {
            if (m_Descriptors[a].priority != m_Descriptors[b].priority)
                return static_cast<uint8_t>(m_Descriptors[a].priority) <
                       static_cast<uint8_t>(m_Descriptors[b].priority);
            return a < b;
        });
}

std::vector<SliceDescriptor> SliceDispatcher::GetSliceDescriptors() const
{
    std::lock_guard<std::mutex> lock(m_Guard);
    return m_Descriptors;
}

std::vector<int8_t> SliceDispatcher::GetEmphasisQpMap() const
{
    std::lock_guard<std::mutex> lock(m_Guard);

    // NVENC emphasis map: one int8_t per macroblock (16x16 for H.264)
    uint32_t mbCols = (m_FrameWidth + 15) / 16;
    uint32_t mbRows = (m_FrameHeight + 15) / 16;
    std::vector<int8_t> qpMap(mbCols * mbRows, 0);

    for (const auto& desc : m_Descriptors) {
        uint32_t startMbRow = desc.yOffset / 16;
        uint32_t endMbRow = (desc.yOffset + desc.height + 15) / 16;
        endMbRow = std::min(endMbRow, mbRows);

        for (uint32_t row = startMbRow; row < endMbRow; row++) {
            for (uint32_t col = 0; col < mbCols; col++) {
                qpMap[row * mbCols + col] = desc.qpDelta;
            }
        }
    }

    return qpMap;
}

void SliceDispatcher::DispatchFrame(const uint8_t* bitstream, uint32_t bitstreamSize,
                                     int64_t pts, bool isKeyframe)
{
    if (!m_Enabled.load() || !m_DispatchCb) return;

    std::lock_guard<std::mutex> lock(m_Guard);

    // Parse bitstream into slice NALUs
    auto sliceNALUs = ParseSliceNALUs(bitstream, bitstreamSize);

    if (sliceNALUs.size() != m_SliceCount) {
        // Fallback: dispatch entire frame as single slice
        EncodedSlice single;
        single.sliceIndex = 0;
        single.totalSlices = 1;
        single.priority = SlicePriority::HIGH;
        single.data = bitstream;
        single.dataSize = bitstreamSize;
        single.pts = pts;
        single.frameWidth = m_FrameWidth;
        single.frameHeight = m_FrameHeight;
        single.sliceYOffset = 0;
        single.sliceHeight = m_FrameHeight;
        single.isKeyframe = isKeyframe;
        m_DispatchCb(single);
        return;
    }

    // Dispatch in priority order
    for (uint32_t dispatchIdx : m_DispatchOrder) {
        if (dispatchIdx >= sliceNALUs.size()) continue;

        const auto& [naluData, naluSize] = sliceNALUs[dispatchIdx];
        const auto& desc = m_Descriptors[dispatchIdx];

        EncodedSlice slice;
        slice.sliceIndex = desc.sliceIndex;
        slice.totalSlices = m_SliceCount;
        slice.priority = desc.priority;
        slice.data = naluData;
        slice.dataSize = naluSize;
        slice.pts = pts;
        slice.frameWidth = m_FrameWidth;
        slice.frameHeight = m_FrameHeight;
        slice.sliceYOffset = desc.yOffset;
        slice.sliceHeight = desc.height;
        slice.isKeyframe = isKeyframe;

        m_DispatchCb(slice);
    }
}

SlicePriority SliceDispatcher::GetSlicePriority(uint32_t sliceIndex) const
{
    if (m_SliceCount == 0 || m_FrameHeight == 0) return SlicePriority::NORMAL;

    // Compute the normalized center Y of this slice
    float sliceCenterY = (static_cast<float>(sliceIndex) + 0.5f) / static_cast<float>(m_SliceCount);

    // Find which priority region this slice center falls into
    for (const auto& region : m_PriorityRegions) {
        if (sliceCenterY >= region.yStartNorm && sliceCenterY < region.yEndNorm) {
            return region.priority;
        }
    }

    return SlicePriority::NORMAL;
}

std::vector<std::pair<const uint8_t*, uint32_t>> SliceDispatcher::ParseSliceNALUs(
    const uint8_t* bitstream, uint32_t size) const
{
    std::vector<std::pair<const uint8_t*, uint32_t>> nalus;

    // Find Annex B start codes (0x00000001 or 0x000001)
    // NVENC outputs one start code per slice NALU
    std::vector<uint32_t> startPositions;

    for (uint32_t i = 0; i + 3 < size; i++) {
        if (bitstream[i] == 0x00 && bitstream[i + 1] == 0x00) {
            if (bitstream[i + 2] == 0x01) {
                startPositions.push_back(i + 3);
                i += 2;
            } else if (i + 3 < size && bitstream[i + 2] == 0x00 && bitstream[i + 3] == 0x01) {
                startPositions.push_back(i + 4);
                i += 3;
            }
        }
    }

    // Filter to only slice NALUs (skip SPS, PPS, SEI)
    // H.264 slice NALU types: 1 (non-IDR), 5 (IDR)
    // HEVC slice NALU types: 0-9 (VCL NALUs)
    std::vector<uint32_t> sliceStarts;
    for (uint32_t pos : startPositions) {
        if (pos >= size) continue;
        uint8_t naluType = bitstream[pos] & 0x1F; // H.264 NALU type
        if (naluType == 1 || naluType == 5) {
            sliceStarts.push_back(pos);
        }
    }

    // Build slice data pointers
    for (size_t i = 0; i < sliceStarts.size(); i++) {
        uint32_t start = sliceStarts[i];
        uint32_t end = (i + 1 < sliceStarts.size())
            ? sliceStarts[i + 1] - 4  // Back up past next start code
            : size;

        // Find the actual end (before next start code)
        if (i + 1 < sliceStarts.size()) {
            // Search backwards from next NALU start for the start code
            uint32_t nextStart = sliceStarts[i + 1];
            if (nextStart >= 4 && bitstream[nextStart - 4] == 0x00 &&
                bitstream[nextStart - 3] == 0x00 && bitstream[nextStart - 2] == 0x00 &&
                bitstream[nextStart - 1] == 0x01) {
                end = nextStart - 4;
            } else if (nextStart >= 3 && bitstream[nextStart - 3] == 0x00 &&
                       bitstream[nextStart - 2] == 0x00 && bitstream[nextStart - 1] == 0x01) {
                end = nextStart - 3;
            }
        }

        if (end > start) {
            nalus.emplace_back(&bitstream[start], end - start);
        }
    }

    return nalus;
}

} // namespace nsdk::video
