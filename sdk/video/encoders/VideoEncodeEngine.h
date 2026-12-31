/*
 * NimbusStream SDK — Abstract Video Encode Engine
 * AMD ref: sdk/video/encoders/VideoEncodeEngine.h
 * Namespace: nsdk::video
 *
 * Abstract base for NVENC encoders (H.264, HEVC, AV1).
 * Manages NVENC session lifecycle, input/output buffer pools,
 * rate control, and dynamic reconfiguration.
 *
 * AMD uses AMFComponent (COM). We use NVENC C API directly via
 * NV_ENCODE_API_FUNCTION_LIST loaded from nvEncodeAPI.dll/libnvidia-encode.so.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "../Defines.h"
#include "transports/transport-common/Video.h"

#include <cuda.h>
#include <nvEncodeAPI.h>

#include <atomic>
#include <memory>
#include <vector>
#include <mutex>
#include <cstdint>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // VideoEncodeEngine — abstract NVENC encoder base
    //
    // AMD equivalent: ssdk::video::VideoEncodeEngine
    //   - AMD wraps AMFComponent (COM-style encoder with SubmitInput/QueryOutput)
    //   - We wrap the NVENC C API directly via NV_ENCODE_API_FUNCTION_LIST
    //
    // Concrete subclasses (NvencH264Encoder, NvencHEVCEncoder, NvencAV1Encoder)
    // implement codec-specific parameter configuration and frame type detection.
    //
    // Lifecycle:
    //   1. Construct with CUcontext
    //   2. Init(EncoderConfig) — loads NVENC, opens session, allocates buffers
    //   3. SubmitFrame() / GetEncodedFrame() loop
    //   4. Terminate() — flushes, destroys buffers, closes session
    // ─────────────────────────────────────────────────────────────────────────

    class VideoEncodeEngine
    {
    public:
        typedef std::shared_ptr<VideoEncodeEngine> Ptr;

    protected:
        explicit VideoEncodeEngine(CUcontext cudaCtx);

    private:
        VideoEncodeEngine(const VideoEncodeEngine&) = delete;
        VideoEncodeEngine& operator=(const VideoEncodeEngine&) = delete;

    public:
        virtual ~VideoEncodeEngine();

        // ── Session lifecycle ────────────────────────────────────────────────

        /// Load NVENC, open session, configure codec, allocate buffers.
        bool Init(const EncoderConfig& config);

        /// Flush pending frames, destroy buffers, close NVENC session.
        void Terminate();

        // ── Encode operations ────────────────────────────────────────────────

        /// Submit one frame from CUDA device memory for encoding.
        /// @param inputPtr   CUdeviceptr to NV12/P010 surface in device memory
        /// @param inputPitch Pitch (stride) of the input surface in bytes
        /// @param pts        Presentation timestamp (microseconds)
        /// @param flags      Optional NV_ENC_PIC_FLAG_* (e.g., FORCEIDR)
        bool SubmitFrame(CUdeviceptr inputPtr, uint32_t inputPitch,
                         npts pts, uint32_t flags = 0);

        /// Retrieve the next encoded bitstream packet.
        /// @param bitstream  Output: encoded NAL units / OBU data
        /// @param pts        Output: presentation timestamp of encoded frame
        /// @param frameType  Output: IDR, I, P, B classification
        bool GetEncodedFrame(std::vector<uint8_t>& bitstream, npts& pts,
                             transport_common::VideoFrame::SubframeType& frameType);

        /// Send EOS to encoder and drain all remaining frames.
        bool Flush();

        /// Alias for Flush(). AMD has separate Flush (discard) and Drain (process).
        /// Our Flush sends EOS which matches AMD's Drain semantics.
        inline bool Drain() { return Flush(); }

        // ── Dynamic reconfiguration ─────────────────────────────────────────

        /// Change bitrate on-the-fly via NvEncReconfigureEncoder.
        bool UpdateBitrate(uint32_t newBitrate);

        /// Change framerate on-the-fly via NvEncReconfigureEncoder.
        bool UpdateFramerate(uint32_t num, uint32_t den);

        /// Change resolution on-the-fly (requires maxWidth/maxHeight at init).
        /// Automatically forces an IDR after resolution change.
        bool UpdateResolution(uint32_t width, uint32_t height);

        // ── Error resilience ─────────────────────────────────────────────────

        /// Invalidate a reference frame at the given timestamp for error recovery.
        bool InvalidateRefFrame(npts timestamp);

        // ── Pure virtual — codec-specific (implemented by concrete encoders) ─

        /// Human-readable codec name: "H.264", "HEVC", "AV1".
        virtual const char* GetCodecName() const noexcept = 0;

        /// Configure codec-specific parameters in NV_ENC_INITIALIZE_PARAMS.
        /// Called during Init() after preset config is loaded.
        /// Concrete encoders set encodeGUID, profileGUID, codec-specific config.
        virtual bool ConfigureCodecParams(NV_ENC_INITIALIZE_PARAMS& initParams) = 0;

        /// The most this stream may use, in bits per second. NVENC refuses to start
        /// or change to anything above the level it is set to.
        virtual uint32_t MaxBitrate() const noexcept { return UINT32_MAX; }

        /// Codec-specific additions to one picture (e.g. HDR10 SEI). Anything
        /// referenced must stay valid until the encoder is terminated.
        virtual void ConfigurePicParams(NV_ENC_PIC_PARAMS& /*picParams*/, bool /*keyFrame*/) {}

        /// Classify the encoded frame type from lock bitstream output.
        virtual bool DetermineFrameType(
            const NV_ENC_LOCK_BITSTREAM& lockParams,
            transport_common::VideoFrame::SubframeType& type) const = 0;

        /// Whether this codec supports HDR encoding on current hardware.
        virtual bool IsHDRSupported() const noexcept = 0;

        /// Enable or disable HDR metadata injection.
        virtual bool EnableHDR(bool enable) = 0;

        /// GAP 8: AMD 1:1 — IsHDREnabled() getter.
        /// AMD: `virtual bool IsHDREnabled() const noexcept { return false; }`
        /// Returns whether HDR encoding is currently active.
        virtual bool IsHDREnabled() const noexcept { return false; }

        /// Retrieve sequence header (SPS/PPS for H.264/HEVC, SeqHdr for AV1).
        virtual bool GetExtraData(std::vector<uint8_t>& extraData) = 0;

        /// GAP 3: AMD 1:1 — ForceKeyFrame() on the encoder engine.
        /// AMD: `virtual AMF_RESULT ForceKeyFrame(amf::AMFData* pSurface, bool bSet = true) = 0`
        /// NVIDIA equivalent: sets NV_ENC_PIC_FLAG_FORCEIDR on the next SubmitFrame().
        /// This is used at session boundaries (OnReadyToReceiveVideo) and
        /// resolution changes — NOT for error recovery (use Intra Refresh).
        virtual bool ForceKeyFrame(bool set = true);

        /// GAP 4: AMD 1:1 — GetNumOfEncoderInstances().
        /// AMD: `virtual AMF_RESULT GetNumOfEncoderInstances(size_t& numOfInstances) const = 0`
        /// NVIDIA: queries NV_ENC_CAPS_NUM_ENCODER_ENGINES via nvEncGetEncodeCaps.
        /// Returns the number of NVENC engines on the GPU (e.g., 3 on L40S/AD102).
        virtual bool GetNumOfEncoderInstances(size_t& numOfInstances) const;

        /// GAP 5: AMD 1:1 — IsFormatSupported().
        /// AMD: `virtual bool IsFormatSupported(AMF_SURFACE_FORMAT, bool hdr, AMFSurface*) const`
        /// NVIDIA: queries nvEncGetInputFormats() for the current codec GUID.
        virtual bool IsFormatSupported(PixelFormat format, bool hdr) const;

        /// GAP 10: AMD 1:1 — GetPreferredSDRFormat / GetPreferredHDRFormat.
        /// AMD exposes preferred surface formats for SDR and HDR encoding.
        /// NVIDIA: NV12 for SDR (8-bit 4:2:0), P010 for HDR (10-bit 4:2:0).
        inline PixelFormat GetPreferredSDRFormat() const noexcept { return m_PreferredSDRFormat; }
        inline PixelFormat GetPreferredHDRFormat() const noexcept { return m_PreferredHDRFormat; }

        // ── Accessors ────────────────────────────────────────────────────────

        inline const EncoderConfig& GetConfig() const noexcept { return m_Config; }
        inline uint32_t GetWidth() const noexcept { return m_Config.width; }
        inline uint32_t GetHeight() const noexcept { return m_Config.height; }
        inline uint32_t GetBitrate() const noexcept { return m_Config.averageBitRate; }
        inline bool IsInitialized() const noexcept { return m_Initialized; }
        /// Windows-only NVENC completion-event mode. Linux always remains
        /// synchronous because NVIDIA does not support async encode there.
        inline bool IsAsyncMode() const noexcept { return m_AsyncMode; }
        /// Number of successfully submitted output buffers not yet consumed in
        /// submission order. Used by the dedicated Windows output thread.
        inline uint32_t GetPendingFrameCount() const noexcept
        {
            const int32_t pending = m_PendingFrames.load(std::memory_order_acquire);
            return pending > 0 ? static_cast<uint32_t>(pending) : 0;
        }

        /// GAP 9: AMD 1:1 — GetFramerate() single-float accessor.
        /// AMD: `inline float GetFramerate() const noexcept { return m_Framerate; }`
        inline float GetFramerate() const noexcept
        {
            return (m_Config.frameRateDen > 0)
                ? static_cast<float>(m_Config.frameRateNum) / static_cast<float>(m_Config.frameRateDen)
                : 0.0f;
        }

        /// GAP 7: AMD 1:1 — m_Instance for multi-encoder support.
        /// AMD: `size_t m_Instance = 0` — supports multiple encoder instances per GPU.
        inline size_t GetInstance() const noexcept { return m_Instance; }

        /// GAP 6: AMD 1:1 — input color parameters accessor.
        inline const ColorParameters& GetInputColorParameters() const noexcept { return m_Config.inputColorParams; }

    protected:
        // ── NVENC library + session helpers ──────────────────────────────────

        /// Load nvEncodeAPI.dll / libnvidia-encode.so and populate m_NvEncFn.
        bool LoadNvEncAPI();

        /// Open NVENC encode session with CUDA device type.
        bool OpenEncodeSession();

        /// Register CUDA input resources + create bitstream output buffers.
        bool AllocateBuffers(uint32_t count);

        /// Retrieve and discard every submitted frame (bounded wait).
        void DrainPendingFrames();

        /// Release the input mapping of an output slot. NVENC may read the
        /// input until NvEncLockBitstream has returned for that frame.
        void UnmapInput(uint32_t slot);

        /// Unregister inputs, destroy bitstream buffers.
        void DestroyBuffers();

        /// Phase 1 zero-copy: register the caller-owned CUDA buffer with NVENC
        /// (once, and re-register if the pointer/pitch changes on realloc), so
        /// SubmitFrame can encode from it directly with no internal copy.
        /// Returns true if m_ExternalInput holds a valid registration for ptr.
        bool EnsureExternalInputRegistered(CUdeviceptr ptr, uint32_t pitch);

        /// Align a value up to the given alignment boundary.
        static uint64_t AlignValue(uint64_t value, uint64_t alignment);

        /// Map PixelFormat enum to NV_ENC_BUFFER_FORMAT.
        static NV_ENC_BUFFER_FORMAT ToNvEncBufferFormat(PixelFormat fmt);

        /// Whether NVENC itself converts the input from RGB to YUV.
        bool IsRgbInput() const noexcept
        {
            return m_Config.inputFormat == PixelFormat::ARGB || m_Config.inputFormat == PixelFormat::ABGR;
        }

        /// VUI for an 8-bit SDR desktop that NVENC converts to YUV itself.
        /// HEVC uses the same structure (typedef in nvEncodeAPI.h).
        static void DescribeSdrRgbInput(NV_ENC_CONFIG_H264_VUI_PARAMETERS& vui);

        /// Map RateControlMode enum to NV_ENC_PARAMS_RC_MODE.
        static NV_ENC_PARAMS_RC_MODE ToNvEncRCMode(RateControlMode mode);

    protected:
        // ── CUDA context ─────────────────────────────────────────────────────
        CUcontext                       m_CudaCtx      = nullptr;

        // ── NVENC session ────────────────────────────────────────────────────
        void*                           m_Encoder       = nullptr;
        NV_ENCODE_API_FUNCTION_LIST     m_NvEncFn       = {};

        // ── Library handle ───────────────────────────────────────────────────
        void*                           m_LibHandle     = nullptr;

        // ── Configuration ────────────────────────────────────────────────────
        EncoderConfig                   m_Config        = {};
        NV_ENC_INITIALIZE_PARAMS        m_InitParams    = {};
        NV_ENC_CONFIG                   m_EncodeConfig  = {};

        // ── Buffer pools ─────────────────────────────────────────────────────
        struct RegisteredInput
        {
            NV_ENC_REGISTERED_PTR   regPtr      = nullptr;
            NV_ENC_INPUT_PTR        mappedPtr   = nullptr;
            CUdeviceptr             devPtr      = 0;
            uint32_t                pitch       = 0;
            bool                    mapped      = false;
        };

        struct BitstreamBuffer
        {
            NV_ENC_OUTPUT_PTR       ptr         = nullptr;
#ifdef _WIN32
            // NVIDIA requires one distinct registered completion event for
            // every output bitstream buffer in asynchronous mode.
            void*                   completionEvent = nullptr;
            bool                    eventRegistered = false;
#endif
        };

        std::vector<RegisteredInput>    m_InputBuffers;
        std::vector<BitstreamBuffer>    m_OutputBuffers;
        std::atomic<uint32_t>            m_CurrentInput{0};
        std::atomic<uint32_t>            m_CurrentOutput{0};
        // Protects the per-ring-slot mapped state while the capture thread
        // submits and the Windows completion thread unlocks/unmaps it.
        std::mutex                       m_AsyncBufferGuard;
        bool                             m_AsyncMode = false;

        // ── Phase 1 zero-copy input ──────────────────────────────────────────
        // When m_ZeroCopyInput is true, NVENC encodes directly from the caller's
        // CUDA buffer. m_ExternalInput caches the single registration of that
        // buffer (AVStreamer reuses one m_OwnedCudaBuffer, reallocated only on
        // resolution change), so we register once and reuse across frames.
        bool                            m_ZeroCopyInput = false;
        RegisteredInput                 m_ExternalInput;

        // ── Pending frame tracking ────────────────────────────────────────────
        // Counts frames submitted but not yet retrieved.
        // SubmitFrame increments, GetEncodedFrame decrements.
        // GetEncodedFrame returns false immediately if count == 0.
        std::atomic<int32_t>            m_PendingFrames{0};

        // ── State ────────────────────────────────────────────────────────────
        bool                            m_Initialized   = false;
        std::recursive_mutex            m_Guard;

        // ── GAP 7: AMD 1:1 — multi-encoder instance index ───────────────────
        // AMD: `size_t m_Instance = 0` — supports multiple encoder instances per GPU.
        // Used when a single GPU has multiple NVENC engines (e.g., L40S has 3).
        size_t                          m_Instance      = 0;

        // ── GAP 3: ForceKeyFrame flag ────────────────────────────────────────
        // Set by ForceKeyFrame(), consumed by SubmitFrame() on next call.
        std::atomic<bool>               m_ForceKeyFrameFlag{false};

        // ── GAP 10: Preferred surface formats ────────────────────────────────
        // AMD: m_PreferredSDRFormat, m_PreferredHDRFormat
        // NVIDIA: NV12 for SDR, P010 (YUV420_10BIT) for HDR
        PixelFormat                     m_PreferredSDRFormat = PixelFormat::NV12;
        PixelFormat                     m_PreferredHDRFormat = PixelFormat::YUV420_10BIT;
    };

} // namespace nsdk::video
