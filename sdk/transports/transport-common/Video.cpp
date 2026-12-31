/*
 * NimbusStream SDK — Video Frame Implementations
 *
 * File #006
 * AMD reference: sdk/transports/transport-common/Video.cpp
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's Video.cpp implements:
 *   - VideoFrame constructors (ViewType and viewIdx variants)
 *   - VideoFrame::GetSubframeBuffer (AMFBuffer** with Acquire() ref counting)
 *   - TransmittableVideoFrame::AddSubframe (pts/duration validation, AMFBuffer*)
 *   - TransmittableVideoFrame::CalculateRequiredBufferSize (sum of AMFBuffer sizes)
 *   - TransmittableVideoFrame::ConstructFrame (memcpy all subframes into contiguous buf)
 *   - TransmittableVideoFrame::GetSubframeOfs (byte offset of subframe in frame)
 *   - ReceivableVideoFrame constructors (AMFContext* for buffer allocation)
 *   - ReceivableVideoFrame::ParseBuffer (AllocBuffer + memcpy per registered subframe)
 *   - Cursor constructor (AMFSurface*, AMFPoint, AMFSize, Type)
 *   - Cursor::GetBitmap (AMFSurface** with Acquire() ref counting)
 *   - VideoStreamDescriptor constructor (auto-generates description string)
 *
 * NimbusStream changes:
 *   - AMFBuffer → NBufferPtr (shared_ptr<NBuffer>)
 *   - AMFSurface → NSurfacePtr (shared_ptr<NSurface>)
 *   - AMFContext → NContext* (allocates NBufferPtr instead of AMFBuffer)
 *   - AMF_RESULT → bool (true = success, false = failure)
 *   - amf_pts → npts
 *   - AMFSize → NSize, AMFPoint → NPoint, AMFRect → NRect
 *   - No AMF TraceAdapter — we use simple return codes
 *   - Same logic, same patterns, same member variables
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "Video.h"

#include <sstream>

namespace nsdk::transport_common
{
    // =========================================================================
    // VideoFrame
    // =========================================================================

    VideoFrame::VideoFrame(ViewType viewType, npts originPts, int64_t sequenceNumber, bool discontinuity) :
        m_OriginPts(originPts),
        m_ViewType(viewType),
        m_SequenceNumber(sequenceNumber),
        m_Discontinuity(discontinuity)
    {
    }

    VideoFrame::VideoFrame(uint32_t viewIdx, npts originPts, int64_t sequenceNumber, bool discontinuity) :
        m_OriginPts(originPts),
        m_ViewType(ViewType::MULTIVIEW),
        m_ViewIdx(viewIdx),
        m_SequenceNumber(sequenceNumber),
        m_Discontinuity(discontinuity)
    {
    }

    bool VideoFrame::GetSubframeBuffer(size_t idx, NBufferPtr* buf) const
    {
        if (buf == nullptr)
        {
            return false;
        }
        if (idx >= m_Subframes.size())
        {
            return false;
        }

        // NBufferPtr is a shared_ptr — assignment increments the ref count
        // automatically, matching AMD's Acquire() semantics.
        *buf = m_Subframes[idx].m_Buf;
        return true;
    }

    // =========================================================================
    // TransmittableVideoFrame
    // =========================================================================

    TransmittableVideoFrame::TransmittableVideoFrame(ViewType viewType, npts originPts, int64_t sequenceNumber, bool discontinuity) :
        VideoFrame(viewType, originPts, sequenceNumber, discontinuity)
    {
    }

    TransmittableVideoFrame::TransmittableVideoFrame(uint32_t viewIdx, npts originPts, int64_t sequenceNumber, bool discontinuity) :
        VideoFrame(viewIdx, originPts, sequenceNumber, discontinuity)
    {
    }

    bool TransmittableVideoFrame::AddSubframe(SubframeType type, const NBufferPtr& subframe)
    {
        if (subframe == nullptr || type == SubframeType::UNKNOWN)
        {
            return false;
        }

        // AMD validates that all subframes share the same pts and duration.
        // First subframe sets the frame's pts/duration; subsequent subframes
        // must match exactly.
        if (m_Pts == -1)
        {
            m_Pts = subframe->GetPts();
            m_Duration = subframe->GetDuration();
        }
        if (m_Pts != subframe->GetPts() || m_Duration != subframe->GetDuration())
        {
            // Subframe timestamp or duration mismatch
            return false;
        }

        m_Subframes.push_back({ subframe, type });
        return true;
    }

    size_t TransmittableVideoFrame::CalculateRequiredBufferSize() const noexcept
    {
        size_t totalSize = 0;
        for (const auto& it : m_Subframes)
        {
            totalSize += it.m_Buf->GetSize();
        }
        return totalSize;
    }

    bool TransmittableVideoFrame::ConstructFrame(void* buf) const
    {
        if (buf == nullptr)
        {
            return false;
        }

        uint8_t* dest = static_cast<uint8_t*>(buf);
        for (const auto& it : m_Subframes)
        {
            size_t curSize = it.m_Buf->GetSize();
            std::memcpy(dest, it.m_Buf->GetNative(), curSize);
            dest += curSize;
        }
        return true;
    }

    size_t TransmittableVideoFrame::GetSubframeOfs(size_t idx) const
    {
        // AMD starts at i=1 and sums sizes of subframes [0..idx-1].
        // This gives the byte offset of subframe[idx] within the
        // contiguous buffer produced by ConstructFrame().
        size_t ofs = 0;
        for (size_t i = 1; i < idx; i++)
        {
            ofs += m_Subframes[i - 1].m_Buf->GetSize();
        }
        return ofs;
    }

    // =========================================================================
    // ReceivableVideoFrame
    // =========================================================================

    static constexpr std::size_t SF_OFS = 0, SF_SIZE = 1, SF_TYPE = 2;

    ReceivableVideoFrame::ReceivableVideoFrame(NContext* context, ViewType viewType, npts originPts, int64_t sequenceNumber, bool discontinuity) :
        VideoFrame(viewType, originPts, sequenceNumber, discontinuity),
        m_Context(context)
    {
    }

    ReceivableVideoFrame::ReceivableVideoFrame(NContext* context, uint32_t viewIdx, npts originPts, int64_t sequenceNumber, bool discontinuity) :
        VideoFrame(viewIdx, originPts, sequenceNumber, discontinuity),
        m_Context(context)
    {
    }

    bool ReceivableVideoFrame::ParseBuffer(const void* buf)
    {
        // AMD checks m_Context != nullptr and m_RegisteredSubframes.size() > 0,
        // returning AMF_NOT_INITIALIZED if either fails.
        // We don't need AMFContext for allocation — we create NBufferPtr directly.
        if (m_RegisteredSubframes.size() == 0)
        {
            return false;
        }

        m_Subframes.clear();
        for (const auto& it : m_RegisteredSubframes)
        {
            size_t subframeOfs  = std::get<SF_OFS>(it);
            size_t subframeSize = std::get<SF_SIZE>(it);
            SubframeType subframeType = std::get<SF_TYPE>(it);

            // Allocate a new NBuffer and copy the subframe data from the
            // received contiguous buffer. AMD uses AMFContext::AllocBuffer()
            // for this; we allocate directly via make_shared.
            auto subframeBuf = std::make_shared<NBuffer>();
            subframeBuf->data->resize(subframeSize);
            std::memcpy(subframeBuf->data->data(),
                        static_cast<const uint8_t*>(buf) + subframeOfs,
                        subframeSize);
            subframeBuf->SetPts(m_Pts);
            subframeBuf->SetDuration(m_Duration);

            m_Subframes.push_back({ subframeBuf, subframeType });
        }
        return true;
    }

    // =========================================================================
    // Cursor
    // =========================================================================

    Cursor::Cursor(NSurfacePtr bitmap, const NPoint& hotspot, const NSize& resolution, Type type) :
        m_Bitmap(std::move(bitmap)),
        m_Hotspot(hotspot),
        m_ServerDisplayResolution(resolution),
        m_Type(type)
    {
    }

    Cursor::Cursor(const void* bitmapData, int width, int height, int pitch,
                   const NPoint& hotspot, const NSize& resolution, Type type) :
        m_Hotspot(hotspot),
        m_ServerDisplayResolution(resolution),
        m_Type(type)
    {
        if (bitmapData != nullptr && width > 0 && height > 0 && pitch > 0)
        {
            auto data = std::make_shared<std::vector<uint8_t>>();
            size_t totalSize = static_cast<size_t>(pitch) * static_cast<size_t>(height);
            data->assign(static_cast<const uint8_t*>(bitmapData),
                         static_cast<const uint8_t*>(bitmapData) + totalSize);
            NSize surfaceSize = {static_cast<int32_t>(width), static_cast<int32_t>(height)};
            m_Bitmap = std::make_shared<NSurface>(data, surfaceSize, static_cast<size_t>(pitch));
        }
    }

    bool Cursor::GetBitmap(NSurfacePtr* bitmap) noexcept
    {
        if (bitmap == nullptr)
        {
            return false;
        }
        if (m_Bitmap == nullptr)
        {
            return false;
        }

        // NSurfacePtr is a shared_ptr — assignment increments the ref count
        // automatically, matching AMD's Acquire() semantics on AMFSurface.
        *bitmap = m_Bitmap;
        return true;
    }

    // =========================================================================
    // VideoStreamDescriptor
    // =========================================================================

    VideoStreamDescriptor::VideoStreamDescriptor(uint32_t sourceID, const char* description, const char* codec,
                                                 const NSize& resolution, float framerate, int32_t bitrate,
                                                 ColorDepth colordepth, ViewType viewType, size_t viewCount) :
        m_Codec(codec),
        m_SourceID(sourceID),
        m_Resolution(resolution),
        m_Framerate(framerate),
        m_Bitrate(bitrate),
        m_Depth(colordepth),
        m_ViewType(viewType),
        m_ViewCount(viewCount)
    {
        if (description != nullptr)
        {
            m_Description = description;
        }
        else
        {
            // Auto-generate description string from codec + resolution + framerate.
            // AMD does: "H264, 1920x1080@60"
            std::stringstream desc;
            desc << codec << ", " << resolution.width << 'x' << resolution.height << '@' << framerate;
            m_Description = desc.str();
        }
    }

} // namespace nsdk::transport_common
