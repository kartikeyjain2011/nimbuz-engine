/*
 * NimbusStream SDK — Video Frame Types
 *
 * File #005
 * AMD reference: sdk/transports/transport-common/Video.h
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's Video.h defines:
 *   - Cursor (AMFSurface bitmap, AMFPoint hotspot, AMFSize resolution, Type enum)
 *   - VideoFrame (ViewType, SubframeType, Subframe struct, protected ctors)
 *   - TransmittableVideoFrame (AddSubframe, CalculateRequiredBufferSize, ConstructFrame)
 *   - ReceivableVideoFrame (AMFContext, RegisterSubframe, ParseBuffer)
 *   - VideoStreamDescriptor (sourceID, codec, resolution, framerate, bitrate, ColorDepth, ViewType)
 *
 * NimbusStream changes:
 *   - amf::AMFBuffer → NBufferPtr (shared_ptr<NBuffer>)
 *   - amf::AMFSurface → NSurfacePtr (shared_ptr<NSurface>)
 *   - amf::AMFContext → nsdk::NContext (forward-declared)
 *   - amf_pts → nsdk::npts
 *   - AMFSize → nsdk::NSize, AMFPoint → nsdk::NPoint, AMFRect → nsdk::NRect
 *   - AMF_RESULT → bool (simple success/fail)
 *   - Same class hierarchy, same method signatures, same member variables
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "CodecDescriptor.h"

#include <vector>
#include <memory>
#include <tuple>
#include <string>
#include <cstdint>
#include <cstring>

namespace nsdk
{
    // Forward declaration — replaces amf::AMFContext
    class NContext;
}

namespace nsdk::transport_common
{
    // -------------------------------------------------------------------------
    // NBuffer — host-side data buffer replacing amf::AMFBuffer
    //
    // AMD uses AMFBuffer (COM-style ref-counted GPU/host buffer with
    // GetNative(), GetSize(), GetPts(), SetPts(), GetDuration(), SetDuration(),
    // and Acquire()/Release() ref counting).
    //
    // We use a shared_ptr-managed struct holding a vector<uint8_t> for the
    // encoded bitstream data, plus pts/duration metadata that AMD stores
    // directly on the AMFBuffer object.
    // -------------------------------------------------------------------------

    struct NBuffer
    {
        std::shared_ptr<std::vector<uint8_t>>   data;
        npts                                    pts         = -1;
        npts                                    duration    = -1;

        NBuffer() : data(std::make_shared<std::vector<uint8_t>>()) {}
        explicit NBuffer(size_t initialSize)
            : data(std::make_shared<std::vector<uint8_t>>(initialSize)) {}
        NBuffer(std::shared_ptr<std::vector<uint8_t>> d, npts p, npts dur)
            : data(std::move(d)), pts(p), duration(dur) {}

        inline const uint8_t*   GetNative() const   { return data ? data->data() : nullptr; }
        inline uint8_t*         GetNative()          { return data ? data->data() : nullptr; }
        inline size_t           GetSize() const      { return data ? data->size() : 0; }
        inline npts             GetPts() const       { return pts; }
        inline void             SetPts(npts p)       { pts = p; }
        inline npts             GetDuration() const  { return duration; }
        inline void             SetDuration(npts d)  { duration = d; }
    };

    typedef std::shared_ptr<NBuffer> NBufferPtr;

    // -------------------------------------------------------------------------
    // NSurface — pixel data replacing amf::AMFSurface
    //
    // AMD uses AMFSurface (COM-style ref-counted GPU surface with planes,
    // format, and Acquire()/Release() ref counting).
    //
    // We use a simple struct holding raw pixel data + dimensions + pitch.
    // For GPU surfaces (CUDA), the data pointer may reference device memory.
    // -------------------------------------------------------------------------

    struct NSurface
    {
        std::shared_ptr<std::vector<uint8_t>>   data;
        NSize                                   size        = {};
        size_t                                  pitch       = 0;

        NSurface() = default;
        NSurface(std::shared_ptr<std::vector<uint8_t>> d, const NSize& s, size_t p)
            : data(std::move(d)), size(s), pitch(p) {}

        inline const uint8_t*   GetData() const     { return data ? data->data() : nullptr; }
        inline uint8_t*         GetData()            { return data ? data->data() : nullptr; }
        inline size_t           GetDataSize() const  { return data ? data->size() : 0; }
    };

    typedef std::shared_ptr<NSurface> NSurfacePtr;

    // -------------------------------------------------------------------------
    // Cursor — mouse cursor bitmap + hotspot
    //
    // AMD: ssdk::transport_common::Cursor
    //   - AMFSurface* bitmap, AMFPoint hotspot, AMFSize resolution, Type enum
    //   - GetBitmap(AMFSurface**) returns AMF_RESULT with Acquire() ref counting
    //
    // We replace AMFSurface* with NSurfacePtr and AMF_RESULT with bool.
    // -------------------------------------------------------------------------

    class Cursor
    {
    public:
        enum class Type
        {
            COLOR,
            MONOCHROME
        };

    public:
        Cursor() = default;
        explicit Cursor(NSurfacePtr bitmap, const NPoint& hotspot, const NSize& resolution, Type type);
        Cursor(const void* bitmapData, int width, int height, int pitch,
               const NPoint& hotspot, const NSize& resolution, Type type);

        bool GetBitmap(NSurfacePtr* bitmap) noexcept;
        inline const NPoint& GetHotspot() const noexcept { return m_Hotspot; }
        inline const NSize& GetServerDisplayResolution() const noexcept { return m_ServerDisplayResolution; }
        inline Type GetType() const noexcept { return m_Type; }

    private:
        NSurfacePtr     m_Bitmap;
        NPoint          m_Hotspot                   = {};
        NSize           m_ServerDisplayResolution    = {};
        Type            m_Type                       = Type::COLOR;
    };

    // -------------------------------------------------------------------------
    // VideoFrame — base class for video frames (encoded subframes)
    //
    // AMD: ssdk::transport_common::VideoFrame
    //   - ViewType enum (LEFT, RIGHT, MONOSCOPIC, MULTIVIEW)
    //   - SubframeType enum (UNKNOWN, IDR, I, P, B, SLICE, TRANSPARENCY)
    //   - Subframe struct with AMFBufferPtr + SubframeType
    //   - Protected ctors (ViewType or viewIdx), virtual dtor
    //   - GetSubframeBuffer(idx, AMFBuffer**) returns AMF_RESULT with Acquire()
    //
    // We replace AMFBufferPtr with NBufferPtr and AMF_RESULT with bool.
    // -------------------------------------------------------------------------

    class VideoFrame
    {
    public:
        enum class ViewType
        {
            LEFT = 0,
            RIGHT = 1,
            MONOSCOPIC = 2,
            MULTIVIEW = 3
        };

        enum class SubframeType
        {
            UNKNOWN = -1,
            IDR = 0,
            I,
            P,
            B,
            SLICE,
            TRANSPARENCY
        };

        struct Subframe
        {
            typedef std::vector<Subframe>   Collection;

            NBufferPtr      m_Buf;
            SubframeType    m_Type = SubframeType::UNKNOWN;
        };

    protected:
        explicit VideoFrame(ViewType viewType, npts originPts, int64_t sequenceNumber, bool discontinuity);
        explicit VideoFrame(uint32_t viewIdx, npts originPts, int64_t sequenceNumber, bool discontinuity);

    public:
        virtual ~VideoFrame() = default;

        inline size_t GetSubframeCount() const noexcept { return m_Subframes.size(); }
        inline SubframeType GetSubframeType(size_t idx) const { return m_Subframes[idx].m_Type; }
        bool GetSubframeBuffer(size_t idx, NBufferPtr* buf) const;

        inline ViewType GetViewType() const noexcept { return m_ViewType; }
        inline uint32_t GetViewIndex() const noexcept { return m_ViewIdx; }     //  View index is only valid for the MULTIVIEW type (for use cases like videowalls)

        inline int64_t GetSequenceNumber() const noexcept { return m_SequenceNumber; }

        inline npts GetPts() const noexcept { return m_Pts; }
        inline npts GetDuration() const noexcept { return m_Duration; }

        inline npts GetOriginPts() const noexcept { return m_OriginPts; }

        inline bool IsDiscontinuity() const noexcept { return m_Discontinuity; }

    protected:
        npts                    m_OriginPts         = 0;
        Subframe::Collection    m_Subframes;
        ViewType                m_ViewType          = ViewType::MONOSCOPIC;
        uint32_t                m_ViewIdx           = 0;
        int64_t                 m_SequenceNumber    = 0;
        npts                    m_Pts               = -1;
        npts                    m_Duration          = -1;
        bool                    m_Discontinuity     = false;
    };

    // -------------------------------------------------------------------------
    // TransmittableVideoFrame — server-side frame assembly
    //
    // AMD: ssdk::transport_common::TransmittableVideoFrame
    //   - AddSubframe(SubframeType, AMFBuffer*) with pts/duration validation
    //   - CalculateRequiredBufferSize() — sum of all subframe sizes
    //   - ConstructFrame(void*) — memcpy all subframes into contiguous buffer
    //   - GetSubframeOfs(idx) — byte offset of subframe within constructed frame
    // -------------------------------------------------------------------------

    class TransmittableVideoFrame : public VideoFrame
    {
    public:
        explicit TransmittableVideoFrame(ViewType viewType, npts originPts, int64_t sequenceNumber, bool discontinuity);
        explicit TransmittableVideoFrame(uint32_t viewIdx, npts originPts, int64_t sequenceNumber, bool discontinuity);

        bool AddSubframe(SubframeType type, const NBufferPtr& subframe);

        size_t CalculateRequiredBufferSize() const noexcept;
        bool ConstructFrame(void* buf) const;
        size_t GetSubframeOfs(size_t idx) const;
    };

    // -------------------------------------------------------------------------
    // ReceivableVideoFrame — client-side frame parsing
    //
    // AMD: ssdk::transport_common::ReceivableVideoFrame
    //   - Takes AMFContext* for buffer allocation via AllocBuffer()
    //   - RegisterSubframe(ofs, size, type) — register expected subframe layout
    //   - ParseBuffer(buf) — split received buffer into individual subframes
    //
    // We replace AMFContext* with NContext* for buffer allocation.
    // NContext allocates NBufferPtr instances instead of AMFBuffer.
    // -------------------------------------------------------------------------

    class ReceivableVideoFrame : public VideoFrame
    {
    public:
        explicit ReceivableVideoFrame(NContext* context, ViewType viewType, npts originPts, int64_t sequenceNumber, bool discontinuity);
        explicit ReceivableVideoFrame(NContext* context, uint32_t viewIdx, npts originPts, int64_t sequenceNumber, bool discontinuity);

        inline void RegisterSubframe(size_t ofs, size_t size, SubframeType type) { m_RegisteredSubframes.push_back(RegisteredSubframe(ofs, size, type)); }
        bool ParseBuffer(const void* buf);

        inline void SetPts(npts pts) noexcept { m_Pts = pts; }
        inline void SetDuration(npts duration) noexcept { m_Duration = duration; }

    protected:
        NContext*   m_Context = nullptr;
        typedef std::tuple<size_t, size_t, SubframeType> RegisteredSubframe;
        std::vector<RegisteredSubframe> m_RegisteredSubframes;
    };

    // -------------------------------------------------------------------------
    // VideoStreamDescriptor — describes a video stream's properties
    //
    // AMD: ssdk::transport_common::VideoStreamDescriptor
    //   - sourceID, description, codec, AMFSize resolution, framerate, bitrate
    //   - ColorDepth enum (SDR_8, HDR_10)
    //   - ViewType enum (MONOSCOPIC, STEREOSCOPIC, MULTIVIEW), viewCount
    //   - Auto-generates description string if nullptr passed
    // -------------------------------------------------------------------------

    class VideoStreamDescriptor
    {
    public:
        enum class ColorDepth
        {
            SDR_8,
            HDR_10
        };

        enum class ViewType
        {
            MONOSCOPIC,
            STEREOSCOPIC,
            MULTIVIEW
        };

    public:
        VideoStreamDescriptor() = default;
        VideoStreamDescriptor(uint32_t sourceID, const char* description, const char* codec, const NSize& resolution, float framerate, int32_t bitrate,
                              ColorDepth colordepth = ColorDepth::SDR_8,
                              ViewType viewType = ViewType::MONOSCOPIC, size_t viewCount = 1);

        inline uint32_t GetSourceID() const noexcept { return m_SourceID; }
        inline void SetSourceID(uint32_t id) noexcept { m_SourceID = id; }

        inline const std::string& GetDescription() const noexcept { return m_Description; }
        inline void SetDescription(const std::string& desc) noexcept { m_Description = desc; }

        inline const std::string& GetCodec() const noexcept { return m_Codec; }
        inline void SetCodec(const std::string& codec) noexcept { m_Codec = codec; }

        inline const NSize& GetResolution() const noexcept { return m_Resolution; }
        inline void SetResolution(const NSize& res) noexcept { m_Resolution = res; }

        inline float GetFramerate() const noexcept { return m_Framerate; }
        inline void SetFramerate(float rate) noexcept { m_Framerate = rate; }

        inline int32_t GetBitrate() const noexcept { return m_Bitrate; }
        inline void SetBitrate(int32_t rate) noexcept { m_Bitrate = rate; }

        inline ColorDepth GetColorDepth() const noexcept { return m_Depth; }
        inline void SetColorDepth(ColorDepth depth) noexcept { m_Depth = depth; }

    protected:
        std::string     m_Description;
        std::string     m_Codec;
        uint32_t        m_SourceID      = 0;
        NSize           m_Resolution    = {};
        float           m_Framerate     = 0;
        int32_t         m_Bitrate       = 0;
        ColorDepth      m_Depth         = ColorDepth::SDR_8;
        ViewType        m_ViewType      = ViewType::MONOSCOPIC;
        size_t          m_ViewCount     = 1;
    };

} // namespace nsdk::transport_common
