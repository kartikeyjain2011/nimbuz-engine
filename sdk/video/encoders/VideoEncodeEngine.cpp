// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK — Abstract Video Encode Engine (Implementation)
 * AMD ref: sdk/video/encoders/VideoEncodeEngine.cpp
 * Namespace: nsdk::video
 *
 * NVENC session lifecycle: load library → open session → configure preset →
 * allocate CUDA-registered input + bitstream output buffers → encode loop →
 * flush → destroy → close.
 *
 * Uses CUDA device type (NV_ENC_DEVICE_TYPE_CUDA) for Linux + Windows.
 * Windows uses NVENC completion events and a separate output thread when
 * configured for async mode; Linux remains synchronous because NVIDIA does
 * not support asynchronous encode there.
 *
 * Buffer strategy (matches NVIDIA's official NvEncoderCuda pattern):
 *   - Pre-allocate N CUDA input buffers at init via cuMemAllocPitch
 *   - Register all buffers once via nvEncRegisterResource at init
 *   - SubmitFrame() copies external frame into pre-allocated buffer,
 *     then maps and encodes; GetEncodedFrame() unmaps after the bitstream
 *     lock (nvEncodeAPI.h, NvEncUnmapInputResource)
 *   - DestroyBuffers() unregisters all resources, then frees CUDA memory
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VideoEncodeEngine.h"
#include "../Defines.h"

#ifdef _WIN32
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <atomic>
#include <iostream>

namespace
{
    static constexpr const char* LOG_TAG = "VideoEncodeEngine";
    static constexpr uint32_t DEFAULT_BUFFER_COUNT = 4;

#ifdef _WIN32
    static constexpr const char* NVENC_LIB = "nvEncodeAPI64.dll";
#else
    static constexpr const char* NVENC_LIB = "libnvidia-encode.so.1";
#endif
}

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    VideoEncodeEngine::VideoEncodeEngine(CUcontext cudaCtx)
        : m_CudaCtx(cudaCtx)
    {
        std::memset(&m_NvEncFn, 0, sizeof(m_NvEncFn));
        m_NvEncFn.version = NV_ENCODE_API_FUNCTION_LIST_VER;
        std::memset(&m_InitParams, 0, sizeof(m_InitParams));
        m_InitParams.version = NV_ENC_INITIALIZE_PARAMS_VER;
        std::memset(&m_EncodeConfig, 0, sizeof(m_EncodeConfig));
        m_EncodeConfig.version = NV_ENC_CONFIG_VER;
    }

    VideoEncodeEngine::~VideoEncodeEngine()
    {
        Terminate();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Init — full NVENC session setup
    //
    // Flow per NVENC Programming Guide:
    //   1. LoadLibrary/dlopen → NvEncodeAPICreateInstance
    //   2. NvEncOpenEncodeSessionEx with CUDA context
    //   3. NvEncGetEncodePresetConfigEx for tuning + preset
    //   4. ConfigureCodecParams (virtual — codec-specific)
    //   5. NvEncInitializeEncoder
    //   6. Allocate input (CUDA registered) + output (bitstream) buffers
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::Init(const EncoderConfig& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            Terminate();
        }

        m_Config = config;
        m_Config.averageBitRate = (std::min)(config.averageBitRate, MaxBitrate());
        m_Config.maxBitRate = (std::min)(config.maxBitRate, MaxBitrate());

        // The input/output rings advance in lockstep, which NEED_MORE_INPUT
        // (reordering) breaks; the output side would wait on a slot never written.
        if (m_Config.bFrames != 0)
        {
            std::cerr << "[VideoEncodeEngine] B-frames are not supported; using 0 instead of "
                      << m_Config.bFrames << "\n";
            m_Config.bFrames = 0;
        }

        // Phase 1 zero-copy input: enable via config or env (NIMBUS_ZEROCOPY_INPUT=1).
        // Default OFF — the pre-allocated-copy path runs unchanged unless opted in.
        m_ZeroCopyInput = config.zeroCopyInput;
        if (const char* e = std::getenv("NIMBUS_ZEROCOPY_INPUT"))
        {
            if (e[0] == '1') m_ZeroCopyInput = true;
            else if (e[0] == '0') m_ZeroCopyInput = false;
        }

#ifdef _WIN32
        // NVIDIA's Windows async model holds an input mapping until its
        // per-output completion event fires. The zero-copy source is one
        // capture-owned surface that the next capture tick overwrites, so it
        // cannot safely be reused while NVENC works asynchronously. Use the
        // preallocated four-slot CUDA ring instead; the device-to-device copy
        // is tiny compared with a corrupted frame or a serialized encoder.
        m_AsyncMode = config.enableAsyncMode;
        if (m_AsyncMode && m_ZeroCopyInput)
        {
            std::cerr << "[VideoEncodeEngine] async Windows encode disables zero-copy input "
                         "(capture surface is reused before completion)\n";
            m_ZeroCopyInput = false;
        }
#else
        if (config.enableAsyncMode)
        {
            std::cerr << "[VideoEncodeEngine] async NVENC requested on Linux; "
                         "using synchronous mode (unsupported by NVENC)\n";
        }
        m_AsyncMode = false;
#endif

        // Step 1: Load NVENC library
        if (!LoadNvEncAPI())
        {
            return false;
        }

        // Step 2: Open encode session with CUDA device
        if (!OpenEncodeSession())
        {
            return false;
        }

        // Step 3: Get preset config for the selected tuning info
        NV_ENC_PRESET_CONFIG presetConfig = {};
        presetConfig.version = NV_ENC_PRESET_CONFIG_VER;
        presetConfig.presetCfg.version = NV_ENC_CONFIG_VER;

        // Map our preset enum to NVENC preset GUID (P1-P7)
        GUID presetGUID = NV_ENC_PRESET_P4_GUID; // default
        switch (config.preset)
        {
        case EncoderPreset::P1: presetGUID = NV_ENC_PRESET_P1_GUID; break;
        case EncoderPreset::P2: presetGUID = NV_ENC_PRESET_P2_GUID; break;
        case EncoderPreset::P3: presetGUID = NV_ENC_PRESET_P3_GUID; break;
        case EncoderPreset::P4: presetGUID = NV_ENC_PRESET_P4_GUID; break;
        case EncoderPreset::P5: presetGUID = NV_ENC_PRESET_P5_GUID; break;
        case EncoderPreset::P6: presetGUID = NV_ENC_PRESET_P6_GUID; break;
        case EncoderPreset::P7: presetGUID = NV_ENC_PRESET_P7_GUID; break;
        }

        NV_ENC_TUNING_INFO tuningInfo = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
        switch (config.tuning)
        {
        case EncoderTuning::HIGH_QUALITY:      tuningInfo = NV_ENC_TUNING_INFO_HIGH_QUALITY; break;
        case EncoderTuning::LOW_LATENCY:       tuningInfo = NV_ENC_TUNING_INFO_LOW_LATENCY; break;
        case EncoderTuning::ULTRA_LOW_LATENCY: tuningInfo = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY; break;
        case EncoderTuning::LOSSLESS:          tuningInfo = NV_ENC_TUNING_INFO_LOSSLESS; break;
        }

        // Let subclass set encodeGUID first via ConfigureCodecParams
        m_InitParams.encodeWidth = config.width;
        m_InitParams.encodeHeight = config.height;
        // Per NVIDIA SDK NvEncoder.cpp: darWidth/darHeight must match encode dimensions
        m_InitParams.darWidth = config.width;
        m_InitParams.darHeight = config.height;
        m_InitParams.maxEncodeWidth = config.maxWidth;
        m_InitParams.maxEncodeHeight = config.maxHeight;
        m_InitParams.frameRateNum = config.frameRateNum;
        m_InitParams.frameRateDen = config.frameRateDen;
        m_InitParams.enablePTD = 1; // picture type decision by NVENC
        m_InitParams.enableEncodeAsync = m_AsyncMode ? 1 : 0;
        m_InitParams.enableOutputInVidmem = config.enableOutputInVidmem ? 1 : 0;
        m_InitParams.presetGUID = presetGUID;
        m_InitParams.tuningInfo = tuningInfo;
        m_InitParams.encodeConfig = &m_EncodeConfig;

        // Step 4: Let concrete encoder set codec GUID + codec-specific params
        if (!ConfigureCodecParams(m_InitParams))
        {
            return false;
        }

        // Async needs WDDM; TCC and some vGPU profiles report 0 and would fail init.
        if (m_AsyncMode)
        {
            NV_ENC_CAPS_PARAM asyncCaps = {};
            asyncCaps.version = NV_ENC_CAPS_PARAM_VER;
            asyncCaps.capsToQuery = NV_ENC_CAPS_ASYNC_ENCODE_SUPPORT;
            int asyncSupported = 0;
            if (m_NvEncFn.nvEncGetEncodeCaps(m_Encoder, m_InitParams.encodeGUID, &asyncCaps,
                                             &asyncSupported) != NV_ENC_SUCCESS || asyncSupported == 0)
            {
                std::cerr << "[VideoEncodeEngine] NV_ENC_CAPS_ASYNC_ENCODE_SUPPORT=0; "
                             "using synchronous encode\n";
                m_AsyncMode = false;
                m_InitParams.enableEncodeAsync = 0;
            }
        }

        // Now fetch preset config with the codec GUID set by subclass
        NVENCSTATUS status = m_NvEncFn.nvEncGetEncodePresetConfigEx(
            m_Encoder, m_InitParams.encodeGUID, presetGUID, tuningInfo, &presetConfig);
        if (status != NV_ENC_SUCCESS)
        {
            return false;
        }

        // Start from preset defaults, then override
        m_EncodeConfig = presetConfig.presetCfg;

        // Rate control — Sunshine 1:1 (.sunshine-ref/src/nvenc/nvenc_base.cpp).
        m_EncodeConfig.rcParams.rateControlMode = ToNvEncRCMode(config.rateControl);
        m_EncodeConfig.rcParams.averageBitRate = m_Config.averageBitRate;
        m_EncodeConfig.rcParams.maxBitRate = m_Config.averageBitRate;  // CBR: max == average

        // Sunshine low-latency CBR rate-control knobs (nvenc_base.cpp lines 262-264):
        //   zeroReorderDelay=1, enableLookahead=0, lowDelayKeyFrameScale=1.
        // These keep the encoder from buffering/reordering, which is what makes
        // the per-frame size — and therefore the on-wire bitrate — stay flat.
        m_EncodeConfig.rcParams.zeroReorderDelay = 1;
        m_EncodeConfig.rcParams.enableLookahead = 0;
        m_EncodeConfig.rcParams.lowDelayKeyFrameScale = 1;

        // VBV buffer — Sunshine 1:1 (nvenc_base.cpp line 272):
        //   vbvBufferSize = averageBitRate / framerate  == ONE frame.
        // A single-frame VBV forces a near-constant per-frame size → a FLAT,
        // STABLE bitrate (e.g. steady 20 Mbps). The previous 5-frame VBV (NVIDIA
        // AppEncLowLatency) lets frame sizes swing ±5 frames, which made the
        // measured bitrate wobble. Sunshine — the stability reference — uses 1
        // frame for interactive streaming, so we match it exactly.
        if (config.vbvBufferSize > 0)
        {
            m_EncodeConfig.rcParams.vbvBufferSize = config.vbvBufferSize;
        }
        else if (config.frameRateNum > 0 && config.frameRateDen > 0)
        {
            m_EncodeConfig.rcParams.vbvBufferSize =
                m_Config.averageBitRate * config.frameRateDen / config.frameRateNum;
        }
        // vbvInitialDelay = vbvBufferSize (Sunshine / NVIDIA SDK)
        m_EncodeConfig.rcParams.vbvInitialDelay = m_EncodeConfig.rcParams.vbvBufferSize;

        // Adaptive quantization
        if (config.enableSpatialAQ)
        {
            m_EncodeConfig.rcParams.enableAQ = 1;
            m_EncodeConfig.rcParams.aqStrength = config.aqStrength;
        }
        if (config.enableTemporalAQ)
        {
            m_EncodeConfig.rcParams.enableTemporalAQ = 1;
        }

        // Multi-pass
        switch (config.multiPass)
        {
        case MultiPassMode::QUARTER_RESOLUTION:
            m_EncodeConfig.rcParams.multiPass = NV_ENC_TWO_PASS_QUARTER_RESOLUTION; break;
        case MultiPassMode::FULL_RESOLUTION:
            m_EncodeConfig.rcParams.multiPass = NV_ENC_TWO_PASS_FULL_RESOLUTION; break;
        default:
            m_EncodeConfig.rcParams.multiPass = NV_ENC_MULTI_PASS_DISABLED; break;
        }

        // GOP — 1:1 from SDK AppEncLowLatency.cpp lines 68-69
        // SDK: gopLength = NVENC_INFINITE_GOPLENGTH, frameIntervalP = 1
        m_EncodeConfig.gopLength = config.gopLength;
        m_EncodeConfig.frameIntervalP = config.bFrames + 1;

        // Let subclass apply codec-specific overrides (idrPeriod etc.)
        if (!ConfigureCodecParams(m_InitParams))
        {
            return false;
        }

        // ── Intra Refresh — NVIDIA NVENC PG v13.0 §8.13 ─────────────────
        // "When using infinite GOP length, no intra frames are transmitted
        //  and intra refresh may be a useful mechanism for recovery from
        //  transmission errors."
        //
        // This is NVIDIA's primary automatic error recovery mechanism.
        // NOT PLI/FIR (those are WebRTC-isms that NVIDIA hardware ignores).
        //
        // Intra Refresh gradually replaces macroblocks with intra-coded ones
        // over intraRefreshCnt frames, every intraRefreshPeriod frames.
        // No bitrate spikes (unlike ForceIDR). No feedback channel needed.
        if (config.enableIntraRefresh && config.gopLength == 0xFFFFFFFF)
        {
            // Codec-specific intra refresh config is set by subclass in
            // ConfigureCodecParams(). Here we just validate the intent.
            // H.264: NV_ENC_CONFIG_H264::enableIntraRefresh
            // HEVC:  NV_ENC_CONFIG_HEVC::enableIntraRefresh
            // AV1:   NV_ENC_CONFIG_AV1::enableIntraRefresh (tile-based)
            std::cerr << "[VideoEncodeEngine] Intra Refresh enabled: period="
                      << config.intraRefreshPeriod << " count=" << config.intraRefreshCnt
                      << " (NVIDIA §8.13 error resilience for infinite GOP)\n";
        }

        // Step 5: Initialize encoder
        status = m_NvEncFn.nvEncInitializeEncoder(m_Encoder, &m_InitParams);
        if (status != NV_ENC_SUCCESS)
        {
            return false;
        }

        // Step 6: Allocate buffers
        // NVIDIA's async model requires at least four buffers plus one for
        // every configured B-frame. The current low-latency profile uses zero
        // B-frames (four slots), but retain the documented sizing rule for a
        // future profile change.
        // Async: 8 slots. NVIDIA's 4 is a minimum; at 144 fps four slots are 28 ms,
        // and one slow completion (an NVENC reconfigure, a vGPU time slice) filled
        // them and dropped capture frames ("async input ring full"). Frames are
        // retrieved as each completes, so the extra slots add no steady-state delay.
        constexpr uint32_t kAsyncBufferCount = 8;
        uint32_t bufCount = std::max(m_AsyncMode ? kAsyncBufferCount : DEFAULT_BUFFER_COUNT,
                                     config.bFrames + 4);
        if (!AllocateBuffers(bufCount))
        {
            return false;
        }

        m_Initialized = true;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Terminate
    // ─────────────────────────────────────────────────────────────────────────

    void VideoEncodeEngine::Terminate()
    {
        // m_LibHandle alone is set when opening the session failed.
        if (!m_Initialized && m_Encoder == nullptr && m_LibHandle == nullptr)
        {
            return;
        }

        // nvEncodeAPI.h, NvEncDestroyEncoder: flush before freeing any resource and,
        // in async mode, wait for the flush event. No frame is held back for
        // reordering, so draining first leaves every completion event free for EOS.
        DrainPendingFrames();
        Flush();
        DestroyBuffers();

        if (m_Encoder != nullptr)
        {
            m_NvEncFn.nvEncDestroyEncoder(m_Encoder);
            m_Encoder = nullptr;
        }

        if (m_LibHandle != nullptr)
        {
#ifdef _WIN32
            FreeLibrary(static_cast<HMODULE>(m_LibHandle));
#else
            dlclose(m_LibHandle);
#endif
            m_LibHandle = nullptr;
        }

        m_Initialized = false;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // SubmitFrame — copy into pre-allocated buffer, map, encode, unmap
    //
    // Matches NVIDIA's official NvEncoderCuda pattern:
    //   1. Copy external frame into pre-allocated CUDA buffer (cuCtxPush/Pop
    //      around the CUDA memcpy only — matching CopyToDeviceFrame())
    //   2. Map the pre-registered resource via nvEncMapInputResource
    //   3. Encode via nvEncEncodePicture
    //   4. GetEncodedFrame() unmaps once the bitstream has been locked
    //   NO cuCtx push/pop around any NVENC calls.
    //   NO per-frame register/unregister — resources stay registered for
    //   the entire session lifetime.
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::SubmitFrame(CUdeviceptr inputPtr, uint32_t inputPitch,
                                        npts pts, uint32_t flags)
    {
        if (!m_Initialized) return false;

        // ── Phase 1 zero-copy fast path ─────────────────────────────────────
        // Encode directly from the caller's CUDA buffer with NO internal copy
        // (eliminates one full-frame device→device copy per frame). The
        // pre-allocated-copy path below is left byte-for-byte intact and runs
        // whenever zero-copy is disabled (the default), so this is a pure add.
        if (m_ZeroCopyInput)
        {
            uint32_t outCount = static_cast<uint32_t>(m_OutputBuffers.size());
            if (outCount == 0) return false;
            uint32_t zidx = m_CurrentInput % outCount;
            if (m_ExternalInput.mapped) return false; // previous frame not retrieved yet

            if (!EnsureExternalInputRegistered(inputPtr, inputPitch))
            {
                std::cerr << "[VideoEncodeEngine] zero-copy register FAILED\n";
                return false;
            }

            NV_ENC_MAP_INPUT_RESOURCE zmap = {};
            zmap.version = NV_ENC_MAP_INPUT_RESOURCE_VER;
            zmap.registeredResource = m_ExternalInput.regPtr;
            NVENCSTATUS zst = m_NvEncFn.nvEncMapInputResource(m_Encoder, &zmap);
            if (zst != NV_ENC_SUCCESS)
            {
                std::cerr << "[VideoEncodeEngine] zero-copy nvEncMapInputResource FAILED: "
                          << static_cast<int>(zst) << "\n";
                return false;
            }

            NV_ENC_PIC_PARAMS zpic = {};
            zpic.version = NV_ENC_PIC_PARAMS_VER;
            zpic.inputBuffer = zmap.mappedResource;
            zpic.bufferFmt = zmap.mappedBufferFmt;
            zpic.inputWidth = m_Config.width;
            zpic.inputHeight = m_Config.height;
            zpic.inputPitch = m_ExternalInput.pitch;
            zpic.outputBitstream = m_OutputBuffers[zidx].ptr;
            zpic.inputTimeStamp = static_cast<uint64_t>(pts);
            zpic.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
            zpic.encodePicFlags = flags;
            if (m_ForceKeyFrameFlag.exchange(false))
            {
                zpic.encodePicFlags |= NV_ENC_PIC_FLAG_FORCEIDR;
            }

            zst = m_NvEncFn.nvEncEncodePicture(m_Encoder, &zpic);

            if (zst == NV_ENC_ERR_NEED_MORE_INPUT)
            {
                m_NvEncFn.nvEncUnmapInputResource(m_Encoder, zmap.mappedResource);
                // NVIDIA documents that there is no output buffer to lock for
                // NEED_MORE_INPUT. The input was accepted, but no packet is
                // ready yet (normally only relevant with reordering).
                m_CurrentInput++;
                return true;
            }
            if (zst != NV_ENC_SUCCESS)
            {
                m_NvEncFn.nvEncUnmapInputResource(m_Encoder, zmap.mappedResource);
                std::cerr << "[VideoEncodeEngine] zero-copy nvEncEncodePicture FAILED: "
                          << static_cast<int>(zst) << "\n";
                return false;
            }

            m_ExternalInput.mappedPtr = zmap.mappedResource;
            m_ExternalInput.mapped = true;
            m_CurrentInput++;
            m_PendingFrames.fetch_add(1, std::memory_order_release);
            return true;
        }

        uint32_t bufCount = static_cast<uint32_t>(m_InputBuffers.size());
        if (bufCount == 0) return false;
        uint32_t idx = m_CurrentInput % bufCount;

        RegisteredInput& input = m_InputBuffers[idx];
        {
            // An input mapping remains owned by NVENC until its matching output
            // has been retrieved (on the output thread in async mode). Never overwrite
            // a ring slot early; dropping this capture tick is safer than a
            // race that encodes the next frame into an in-flight surface.
            std::lock_guard<std::mutex> asyncLock(m_AsyncBufferGuard);
            if (input.mapped)
            {
                static std::atomic<uint64_t> s_ringFull{0};
                const uint64_t dropped = s_ringFull.fetch_add(1) + 1;
                if (dropped <= 5 || (dropped % 300) == 0)
                    std::cerr << "[VideoEncodeEngine] async input ring full at slot "
                              << idx << "; dropped " << dropped << " capture frame(s) so far\n";
                return false;
            }
        }

        // ── Step 1: Copy external NvFBC frame into our pre-allocated buffer ──
        // cuCtxPush/Pop around CUDA memory operations only, matching
        // NvEncoderCuda::CopyToDeviceFrame() exactly.
        {
            CUresult cuRes = cuCtxPushCurrent(m_CudaCtx);
            if (cuRes != CUDA_SUCCESS) return false;

            NV_ENC_BUFFER_FORMAT bufFmt = ToNvEncBufferFormat(m_Config.inputFormat);

            // Luma plane copy (device-to-device)
            CUDA_MEMCPY2D copyParams = {};
            copyParams.srcMemoryType = CU_MEMORYTYPE_DEVICE;
            copyParams.srcDevice = inputPtr;
            copyParams.srcPitch = inputPitch;
            copyParams.dstMemoryType = CU_MEMORYTYPE_DEVICE;
            copyParams.dstDevice = input.devPtr;
            copyParams.dstPitch = input.pitch;

            // Width in bytes depends on pixel format
            uint32_t widthInBytes = m_Config.width;
            switch (bufFmt)
            {
            case NV_ENC_BUFFER_FORMAT_YUV420_10BIT:
            case NV_ENC_BUFFER_FORMAT_YUV444_10BIT:
                widthInBytes = m_Config.width * 2;
                break;
            case NV_ENC_BUFFER_FORMAT_ARGB:
            case NV_ENC_BUFFER_FORMAT_ARGB10:
            case NV_ENC_BUFFER_FORMAT_ABGR:
            case NV_ENC_BUFFER_FORMAT_ABGR10:
                widthInBytes = m_Config.width * 4;
                break;
            default:
                widthInBytes = m_Config.width;
                break;
            }

            copyParams.WidthInBytes = widthInBytes;
            copyParams.Height = m_Config.height;

            cuRes = cuMemcpy2D(&copyParams);
            if (cuRes != CUDA_SUCCESS)
            {
                cuCtxPopCurrent(NULL);
                return false;
            }

            // Chroma plane copy for NV12 (interleaved UV at height offset)
            // NV12: 1 chroma plane at height offset, half height
            // YV12/IYUV: 2 chroma planes
            // YUV444: 2 chroma planes at full height
            if (bufFmt == NV_ENC_BUFFER_FORMAT_NV12 ||
                bufFmt == NV_ENC_BUFFER_FORMAT_YUV420_10BIT)
            {
                // Single interleaved chroma plane, half height
                uint32_t chromaHeight = (m_Config.height + 1) / 2;
                uint32_t chromaWidthInBytes = widthInBytes; // same width for NV12 interleaved UV

                CUDA_MEMCPY2D chromaCopy = {};
                chromaCopy.srcMemoryType = CU_MEMORYTYPE_DEVICE;
                chromaCopy.srcDevice = inputPtr + inputPitch * m_Config.height;
                chromaCopy.srcPitch = inputPitch;
                chromaCopy.dstMemoryType = CU_MEMORYTYPE_DEVICE;
                chromaCopy.dstDevice = input.devPtr + input.pitch * m_Config.height;
                chromaCopy.dstPitch = input.pitch;
                chromaCopy.WidthInBytes = chromaWidthInBytes;
                chromaCopy.Height = chromaHeight;

                cuRes = cuMemcpy2D(&chromaCopy);
                if (cuRes != CUDA_SUCCESS)
                {
                    cuCtxPopCurrent(NULL);
                    return false;
                }
            }

            cuCtxPopCurrent(NULL);
        }

        // ── Step 2: Map the pre-registered resource ──
        // NO cuCtxPush/Pop here — NVENC manages the CUDA context internally.
        NV_ENC_MAP_INPUT_RESOURCE mapRes = {};
        mapRes.version = NV_ENC_MAP_INPUT_RESOURCE_VER;
        mapRes.registeredResource = input.regPtr;

        NVENCSTATUS status = m_NvEncFn.nvEncMapInputResource(m_Encoder, &mapRes);
        if (status != NV_ENC_SUCCESS)
        {
            std::cerr << "[VideoEncodeEngine] nvEncMapInputResource FAILED: " << static_cast<int>(status) << "\n";
            return false;
        }

        // ── Step 3: Encode ──
        NV_ENC_PIC_PARAMS picParams = {};
        picParams.version = NV_ENC_PIC_PARAMS_VER;
        picParams.inputBuffer = mapRes.mappedResource;
        picParams.bufferFmt = mapRes.mappedBufferFmt;
        picParams.inputWidth = m_Config.width;
        picParams.inputHeight = m_Config.height;
        // Per nvEncodeAPI.h: "If pitch value is not known, set this to inputWidth."
        // Per NvFBCToGLEnc.c: encParams.inputPitch = frameSize.w
        // For mapped resources the pitch comes from nvEncRegisterResource, but
        // the SDK reference always sets this field explicitly.
        picParams.inputPitch = input.pitch;
        picParams.outputBitstream = m_OutputBuffers[idx].ptr;
#ifdef _WIN32
        if (m_AsyncMode)
        {
            const auto completionEvent =
                static_cast<HANDLE>(m_OutputBuffers[idx].completionEvent);
            if (completionEvent == nullptr)
            {
                m_NvEncFn.nvEncUnmapInputResource(m_Encoder, mapRes.mappedResource);
                std::cerr << "[VideoEncodeEngine] async output event missing for slot "
                          << idx << "\n";
                return false;
            }
            // Auto-reset events should already be reset after a successful
            // wait, but explicitly reset them before a new submission so stale
            // completion cannot unlock a different frame after a retry.
            ResetEvent(completionEvent);
            picParams.completionEvent = completionEvent;
        }
#endif
        picParams.inputTimeStamp = static_cast<uint64_t>(pts);
        picParams.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
        // NOTE (verified against nvEncodeAPI.h line 2279 + §3278): with
        // enablePTD=1 (set in Init), the encoder owns the picture-type decision
        // and NV_ENC_PIC_PARAMS::pictureType is IGNORED — it is only read when
        // enablePTD==0. NV_ENC_PIC_FLAG_FORCEIDR (header line 694) is "only valid
        // when Picture type decision is taken by the Encoder [enablePTD == 1]",
        // so leaving pictureType at 0 is correct and FORCEIDR works via
        // encodePicFlags. NVIDIA's NvEncoder reference samples never set
        // pictureType. Do NOT set it here.

        picParams.encodePicFlags = flags;

        // GAP 3: Consume ForceKeyFrame flag if set via ForceKeyFrame() method.
        // This is the AMD 1:1 pattern where ForceKeyFrame() sets a flag and
        // the next SubmitInput() consumes it.
        if (m_ForceKeyFrameFlag.exchange(false))
        {
            picParams.encodePicFlags |= NV_ENC_PIC_FLAG_FORCEIDR;
        }

        ConfigurePicParams(picParams, m_CurrentInput == 0 ||
                                          (picParams.encodePicFlags & NV_ENC_PIC_FLAG_FORCEIDR) != 0);

        status = m_NvEncFn.nvEncEncodePicture(m_Encoder, &picParams);

        if (status == NV_ENC_ERR_NEED_MORE_INPUT)
        {
            // No output event is associated with NEED_MORE_INPUT, so this
            // mapping can be released immediately and must not enter the
            // completion queue.
            m_NvEncFn.nvEncUnmapInputResource(m_Encoder, mapRes.mappedResource);
            m_CurrentInput++;
            return true;
        }
        if (status != NV_ENC_SUCCESS)
        {
            m_NvEncFn.nvEncUnmapInputResource(m_Encoder, mapRes.mappedResource);
            std::cerr << "[VideoEncodeEngine] nvEncEncodePicture FAILED: " << static_cast<int>(status) << "\n";
            return false;
        }

        // In both modes the input mapping must stay alive until the matching
        // bitstream has been locked: "The client must unmap the buffer after
        // NvEncLockBitstream() API returns successfully" (nvEncodeAPI.h,
        // NvEncUnmapInputResource). NvEncoder::GetEncodedPacket does the same.
        {
            std::lock_guard<std::mutex> asyncLock(m_AsyncBufferGuard);
            input.mappedPtr = mapRes.mappedResource;
            input.mapped = true;
        }

        m_CurrentInput++;
        // Signal that one more encoded frame is available for retrieval
        m_PendingFrames.fetch_add(1, std::memory_order_release);

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GetEncodedFrame — lock bitstream, copy, unlock
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::GetEncodedFrame(std::vector<uint8_t>& bitstream, npts& pts,
                                            transport_common::VideoFrame::SubframeType& frameType)
    {
        if (!m_Initialized) return false;

        // Don't call nvEncLockBitstream unless a frame has been submitted.
        // Calling it on an unwritten buffer returns NV_ENC_ERR_INVALID_PARAM
        // and causes a busy-wait loop consuming 100% CPU.
        if (m_PendingFrames.load(std::memory_order_acquire) <= 0)
            return false;

        uint32_t idx = m_CurrentOutput % static_cast<uint32_t>(m_OutputBuffers.size());

        NV_ENC_LOCK_BITSTREAM lockParams = {};
        lockParams.version = NV_ENC_LOCK_BITSTREAM_VER;
        lockParams.outputBitstream = m_OutputBuffers[idx].ptr;
#ifdef _WIN32
        if (m_AsyncMode)
        {
            const auto completionEvent =
                static_cast<HANDLE>(m_OutputBuffers[idx].completionEvent);
            if (completionEvent == nullptr)
            {
                std::cerr << "[VideoEncodeEngine] async output event missing for slot "
                          << idx << "\n";
                return false;
            }

            // NVENC Programming Guide §3.1: wait for the output buffer's
            // completion event on a secondary thread, then lock with
            // doNotWait=1. This leaves the capture thread free to submit the
            // next frame instead of serializing capture → encode → send.
            const DWORD wait = WaitForSingleObject(completionEvent, 100);
            if (wait == WAIT_TIMEOUT)
            {
                return false;
            }
            if (wait != WAIT_OBJECT_0)
            {
                std::cerr << "[VideoEncodeEngine] WaitForSingleObject failed for "
                          << "output " << idx << ": " << GetLastError() << "\n";
                return false;
            }
            lockParams.doNotWait = 1;
        }
        else
#endif
        {
            lockParams.doNotWait = 0;
        }

        NVENCSTATUS status = m_NvEncFn.nvEncLockBitstream(m_Encoder, &lockParams);
        if (status != NV_ENC_SUCCESS)
        {
            std::cerr << "[VideoEncodeEngine] nvEncLockBitstream failed for output "
                      << idx << ": " << static_cast<int>(status) << "\n";

            // Retire the slot exactly as the success path does: one lost frame is
            // recoverable at the next IDR, a wedged ring is not. In async mode the
            // wait above already consumed this slot's auto-reset completion event
            // and nothing will signal it again for this frame. In sync mode the
            // lock was blocking (NV_ENC_ERR_LOCK_BUSY needs doNotWait=1), so the
            // error is not a retryable one, and the slot still holds its mapping.
            UnmapInput(idx);
            m_CurrentOutput++;
            m_PendingFrames.fetch_sub(1, std::memory_order_release);
            return false;
        }

        // Copy bitstream
        bitstream.resize(lockParams.bitstreamSizeInBytes);
        std::memcpy(bitstream.data(), lockParams.bitstreamBufferPtr, lockParams.bitstreamSizeInBytes);
        pts = static_cast<npts>(lockParams.outputTimeStamp);

        // Determine frame type via codec-specific subclass
        DetermineFrameType(lockParams, frameType);

        m_NvEncFn.nvEncUnlockBitstream(m_Encoder, lockParams.outputBitstream);
        // NVENC no longer references this mapping after the bitstream lock, so
        // the capture thread may safely reuse the matching input slot.
        UnmapInput(idx);
        m_CurrentOutput++;
        // One frame consumed
        m_PendingFrames.fetch_sub(1, std::memory_order_release);
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Flush
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::Flush()
    {
        if (m_Encoder == nullptr) return false;

        NV_ENC_PIC_PARAMS picParams = {};
        picParams.version = NV_ENC_PIC_PARAMS_VER;
        picParams.encodePicFlags = NV_ENC_PIC_FLAG_EOS;
#ifdef _WIN32
        // Async mode requires a valid event on EOS too (nvEncodeAPI.h,
        // NvEncEncodePicture; NvEncoder::SendEOS passes the next slot's). That
        // event is ours alone unless the ring is full, when it still belongs to
        // the oldest pending frame: then only pass it, never reset or wait on it.
        HANDLE flushEvent = nullptr;
        if (m_AsyncMode && !m_OutputBuffers.empty())
        {
            const uint32_t slots = static_cast<uint32_t>(m_OutputBuffers.size());
            const auto event = static_cast<HANDLE>(m_OutputBuffers[m_CurrentInput.load() % slots].completionEvent);
            picParams.completionEvent = event;
            if (event != nullptr && GetPendingFrameCount() < slots)
            {
                ResetEvent(event);
                flushEvent = event;
            }
        }
#endif

        NVENCSTATUS status = m_NvEncFn.nvEncEncodePicture(m_Encoder, &picParams);
#ifdef _WIN32
        if (status == NV_ENC_SUCCESS && flushEvent != nullptr &&
            WaitForSingleObject(flushEvent, 500) != WAIT_OBJECT_0)
        {
            std::cerr << "[VideoEncodeEngine] NVENC flush event not signalled within 500 ms\n";
        }
#endif
        return (status == NV_ENC_SUCCESS);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Dynamic reconfiguration
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::UpdateBitrate(uint32_t newBitrate)
    {
        if (!m_Initialized) return false;
        newBitrate = (std::min)(newBitrate, MaxBitrate());

        // Reconfigure from copies (AppEncLowLatency.cpp): a rejected change must not
        // stick in m_EncodeConfig, or every later reconfigure carries it and fails.
        NV_ENC_CONFIG encodeConfig = m_EncodeConfig;
        NV_ENC_INITIALIZE_PARAMS initParams = m_InitParams;
        initParams.encodeConfig = &encodeConfig;

        encodeConfig.rcParams.averageBitRate = newBitrate;
        // Per NVIDIA SDK AppEncLowLatency: for CBR, maxBitRate = averageBitRate
        encodeConfig.rcParams.maxBitRate = newBitrate;

        // Per SDK reconfigure pattern: VBV = single-frame buffer on reconfigure.
        // The SDK uses (averageBitRate * frameRateDen / frameRateNum) during
        // dynamic reconfigure, with vbvInitialDelay = vbvBufferSize.
        if (m_Config.frameRateNum > 0 && m_Config.frameRateDen > 0)
        {
            encodeConfig.rcParams.vbvBufferSize =
                newBitrate * m_Config.frameRateDen / m_Config.frameRateNum;
            encodeConfig.rcParams.vbvInitialDelay = encodeConfig.rcParams.vbvBufferSize;
        }

        NV_ENC_RECONFIGURE_PARAMS reconfig = {};
        reconfig.version = NV_ENC_RECONFIGURE_PARAMS_VER;
        reconfig.reInitEncodeParams = initParams;

        const NVENCSTATUS status = m_NvEncFn.nvEncReconfigureEncoder(m_Encoder, &reconfig);
        if (status != NV_ENC_SUCCESS)
        {
            std::cerr << "[VideoEncodeEngine] reconfigure bitrate=" << newBitrate
                      << " rejected, status=" << status << "\n";
            return false;
        }
        m_EncodeConfig = encodeConfig;
        m_Config.averageBitRate = newBitrate;
        return true;
    }

    bool VideoEncodeEngine::UpdateFramerate(uint32_t num, uint32_t den)
    {
        if (!m_Initialized) return false;

        NV_ENC_CONFIG encodeConfig = m_EncodeConfig;
        NV_ENC_INITIALIZE_PARAMS initParams = m_InitParams;
        initParams.encodeConfig = &encodeConfig;
        initParams.frameRateNum = num;
        initParams.frameRateDen = den;

        // Update VBV buffer size to match new framerate.
        // Per NVIDIA SDK AppEncLowLatency reconfigure pattern:
        // vbvBufferSize = averageBitRate * frameRateDen / frameRateNum
        // vbvInitialDelay = vbvBufferSize
        if (num > 0 && den > 0)
        {
            encodeConfig.rcParams.vbvBufferSize = m_Config.averageBitRate * den / num;
            encodeConfig.rcParams.vbvInitialDelay = encodeConfig.rcParams.vbvBufferSize;
        }

        NV_ENC_RECONFIGURE_PARAMS reconfig = {};
        reconfig.version = NV_ENC_RECONFIGURE_PARAMS_VER;
        reconfig.reInitEncodeParams = initParams;

        const NVENCSTATUS status = m_NvEncFn.nvEncReconfigureEncoder(m_Encoder, &reconfig);
        if (status != NV_ENC_SUCCESS)
        {
            std::cerr << "[VideoEncodeEngine] reconfigure framerate=" << num << "/" << den
                      << " rejected, status=" << status << "\n";
            return false;
        }
        m_EncodeConfig = encodeConfig;
        m_InitParams.frameRateNum = num;
        m_InitParams.frameRateDen = den;
        m_Config.frameRateNum = num;
        m_Config.frameRateDen = den;
        return true;
    }

    bool VideoEncodeEngine::UpdateResolution(uint32_t width, uint32_t height)
    {
        if (!m_Initialized) return false;
        if (width > m_Config.maxWidth || height > m_Config.maxHeight) return false;

        NV_ENC_INITIALIZE_PARAMS initParams = m_InitParams;
        initParams.encodeWidth = width;
        initParams.encodeHeight = height;
        // Per NVIDIA SDK AppEncLowLatency.cpp DRC case:
        // darWidth/darHeight must match encodeWidth/encodeHeight
        initParams.darWidth = width;
        initParams.darHeight = height;

        NV_ENC_RECONFIGURE_PARAMS reconfig = {};
        reconfig.version = NV_ENC_RECONFIGURE_PARAMS_VER;
        reconfig.reInitEncodeParams = initParams;
        reconfig.forceIDR = 1;
        reconfig.resetEncoder = 1;

        const NVENCSTATUS status = m_NvEncFn.nvEncReconfigureEncoder(m_Encoder, &reconfig);
        if (status != NV_ENC_SUCCESS)
        {
            std::cerr << "[VideoEncodeEngine] reconfigure " << width << "x" << height
                      << " rejected, status=" << status << "\n";
            return false;
        }
        m_InitParams.encodeWidth = width;
        m_InitParams.encodeHeight = height;
        m_InitParams.darWidth = width;
        m_InitParams.darHeight = height;
        m_Config.width = width;
        m_Config.height = height;
        return true;
    }

    bool VideoEncodeEngine::InvalidateRefFrame(npts timestamp)
    {
        if (!m_Initialized) return false;
        return m_NvEncFn.nvEncInvalidateRefFrames(m_Encoder, static_cast<uint64_t>(timestamp)) == NV_ENC_SUCCESS;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GAP 3: ForceKeyFrame — AMD 1:1
    //
    // AMD: `virtual AMF_RESULT ForceKeyFrame(amf::AMFData* pSurface, bool bSet = true) = 0`
    // Sets a flag that SubmitFrame() consumes on the next call, adding
    // NV_ENC_PIC_FLAG_FORCEIDR to the encode flags.
    //
    // This is for session boundaries and resolution changes ONLY.
    // NOT for error recovery (use Intra Refresh + NvEncInvalidateRefFrames).
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::ForceKeyFrame(bool set)
    {
        m_ForceKeyFrameFlag.store(set);
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GAP 4: GetNumOfEncoderInstances — AMD 1:1
    //
    // AMD: queries AMF for number of VCN encoder instances.
    // NVIDIA: queries NV_ENC_CAPS_NUM_ENCODER_ENGINES via nvEncGetEncodeCaps.
    // Returns the number of NVENC engines on the GPU (e.g., 3 on L40S/AD102,
    // 2 on A100, 1 on consumer GPUs).
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::GetNumOfEncoderInstances(size_t& numOfInstances) const
    {
        if (!m_Initialized || m_Encoder == nullptr) return false;

        NV_ENC_CAPS_PARAM capsParam = {};
        capsParam.version = NV_ENC_CAPS_PARAM_VER;
        capsParam.capsToQuery = NV_ENC_CAPS_NUM_ENCODER_ENGINES;

        int capsVal = 0;
        NVENCSTATUS status = m_NvEncFn.nvEncGetEncodeCaps(
            m_Encoder, m_InitParams.encodeGUID, &capsParam, &capsVal);
        if (status != NV_ENC_SUCCESS)
        {
            numOfInstances = 1; // fallback: assume single NVENC
            return false;
        }

        numOfInstances = static_cast<size_t>(capsVal);
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GAP 5: IsFormatSupported — AMD 1:1
    //
    // AMD: `virtual bool IsFormatSupported(AMF_SURFACE_FORMAT, bool hdr, AMFSurface*) const`
    // NVIDIA: queries nvEncGetInputFormats() for the current codec GUID and
    // checks if the requested format is in the supported list.
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::IsFormatSupported(PixelFormat format, bool /*hdr*/) const
    {
        if (!m_Initialized || m_Encoder == nullptr) return false;

        NV_ENC_BUFFER_FORMAT targetFmt = ToNvEncBufferFormat(format);

        uint32_t inputFmtCount = 0;
        NVENCSTATUS status = m_NvEncFn.nvEncGetInputFormatCount(
            m_Encoder, m_InitParams.encodeGUID, &inputFmtCount);
        if (status != NV_ENC_SUCCESS || inputFmtCount == 0) return false;

        std::vector<NV_ENC_BUFFER_FORMAT> inputFmts(inputFmtCount);
        status = m_NvEncFn.nvEncGetInputFormats(
            m_Encoder, m_InitParams.encodeGUID, inputFmts.data(), inputFmtCount, &inputFmtCount);
        if (status != NV_ENC_SUCCESS) return false;

        for (uint32_t i = 0; i < inputFmtCount; i++)
        {
            if (inputFmts[i] == targetFmt) return true;
        }
        return false;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // LoadNvEncAPI — runtime load of NVENC shared library
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::LoadNvEncAPI()
    {
#ifdef _WIN32
        m_LibHandle = LoadLibraryA(NVENC_LIB);
#else
        m_LibHandle = dlopen(NVENC_LIB, RTLD_LAZY);
#endif
        if (m_LibHandle == nullptr) return false;

        typedef NVENCSTATUS(NVENCAPI* PFN_NvEncodeAPICreateInstance)(NV_ENCODE_API_FUNCTION_LIST*);
        PFN_NvEncodeAPICreateInstance createInstance = nullptr;

#ifdef _WIN32
        createInstance = reinterpret_cast<PFN_NvEncodeAPICreateInstance>(
            GetProcAddress(static_cast<HMODULE>(m_LibHandle), "NvEncodeAPICreateInstance"));
#else
        createInstance = reinterpret_cast<PFN_NvEncodeAPICreateInstance>(
            dlsym(m_LibHandle, "NvEncodeAPICreateInstance"));
#endif
        if (createInstance == nullptr) return false;

        // Programming Guide §8.1 / NvEncoder::LoadNvEncApi: refuse a driver older
        // than the header we were built with, and say so.
        typedef NVENCSTATUS(NVENCAPI* PFN_NvEncodeAPIGetMaxSupportedVersion)(uint32_t*);
#ifdef _WIN32
        const auto getMaxVersion = reinterpret_cast<PFN_NvEncodeAPIGetMaxSupportedVersion>(
            GetProcAddress(static_cast<HMODULE>(m_LibHandle), "NvEncodeAPIGetMaxSupportedVersion"));
#else
        const auto getMaxVersion = reinterpret_cast<PFN_NvEncodeAPIGetMaxSupportedVersion>(
            dlsym(m_LibHandle, "NvEncodeAPIGetMaxSupportedVersion"));
#endif
        uint32_t driverVersion = 0;
        constexpr uint32_t kHeaderVersion = (NVENCAPI_MAJOR_VERSION << 4) | NVENCAPI_MINOR_VERSION;
        if (getMaxVersion == nullptr || getMaxVersion(&driverVersion) != NV_ENC_SUCCESS ||
            driverVersion < kHeaderVersion)
        {
            std::cerr << "[VideoEncodeEngine] driver supports NVENC API " << (driverVersion >> 4) << "."
                      << (driverVersion & 0xF) << ", need " << NVENCAPI_MAJOR_VERSION << "."
                      << NVENCAPI_MINOR_VERSION << "\n";
            return false;
        }

        NVENCSTATUS status = createInstance(&m_NvEncFn);
        return (status == NV_ENC_SUCCESS);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // OpenEncodeSession — CUDA device type
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::OpenEncodeSession()
    {
        // NVIDIA NvEncoder.cpp pattern: pass CUcontext directly to
        // nvEncOpenEncodeSessionEx. No context push/pop manipulation needed.
        // The context can be in any state (current or floating).
        // NVENC internally manages context binding from this point.
        NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS sessionParams = {};
        sessionParams.version = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
        sessionParams.device = m_CudaCtx;
        sessionParams.deviceType = NV_ENC_DEVICE_TYPE_CUDA;
        sessionParams.apiVersion = NVENCAPI_VERSION;

        NVENCSTATUS status = m_NvEncFn.nvEncOpenEncodeSessionEx(&sessionParams, &m_Encoder);
        return (status == NV_ENC_SUCCESS && m_Encoder != nullptr);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // AllocateBuffers — pre-allocate CUDA input buffers + register with NVENC
    //
    // Matches NVIDIA's official NvEncoderCuda::AllocateInputBuffers() pattern:
    //   1. cuCtxPushCurrent → allocate N CUDA buffers via cuMemAllocPitch → cuCtxPopCurrent
    //   2. Register each buffer once via nvEncRegisterResource
    //   3. Create N bitstream output buffers
    //
    // Buffers stay registered for the entire session lifetime.
    // SubmitFrame() only maps/unmaps — never registers/unregisters.
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::AllocateBuffers(uint32_t count)
    {
        NV_ENC_BUFFER_FORMAT bufFmt = ToNvEncBufferFormat(m_Config.inputFormat);

        // ── Phase 1 zero-copy: skip private input allocation/registration ────
        // NVENC encodes directly from the caller's CUDA buffer, which is
        // registered lazily in SubmitFrame() via EnsureExternalInputRegistered().
        // Only the output bitstream buffers are needed here.
        if (m_ZeroCopyInput)
        {
            m_InputBuffers.clear();
            m_OutputBuffers.resize(count);
            for (uint32_t i = 0; i < count; i++)
            {
                NV_ENC_CREATE_BITSTREAM_BUFFER createBuf = {};
                createBuf.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
                NVENCSTATUS status = m_NvEncFn.nvEncCreateBitstreamBuffer(m_Encoder, &createBuf);
                if (status != NV_ENC_SUCCESS) return false;
                m_OutputBuffers[i].ptr = createBuf.bitstreamBuffer;
#ifdef _WIN32
                if (m_AsyncMode)
                {
                    HANDLE completionEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    if (completionEvent == nullptr)
                    {
                        std::cerr << "[VideoEncodeEngine] CreateEventW failed for NVENC output "
                                  << i << ": " << GetLastError() << "\n";
                        return false;
                    }

                    NV_ENC_EVENT_PARAMS eventParams = {};
                    eventParams.version = NV_ENC_EVENT_PARAMS_VER;
                    eventParams.completionEvent = completionEvent;
                    status = m_NvEncFn.nvEncRegisterAsyncEvent(m_Encoder, &eventParams);
                    if (status != NV_ENC_SUCCESS)
                    {
                        std::cerr << "[VideoEncodeEngine] nvEncRegisterAsyncEvent failed for "
                                  << "output " << i << ": " << static_cast<int>(status) << "\n";
                        CloseHandle(completionEvent);
                        return false;
                    }
                    m_OutputBuffers[i].completionEvent = completionEvent;
                    m_OutputBuffers[i].eventRegistered = true;
                }
#endif
            }
            m_CurrentInput = 0;
            m_CurrentOutput = 0;
            m_PendingFrames.store(0, std::memory_order_release);
            return true;
        }

        // ── Allocate CUDA input buffers ──
        // cuCtxPush/Pop around CUDA memory allocation only,
        // matching NvEncoderCuda::AllocateInputBuffers() exactly.
        m_InputBuffers.resize(count);

        {
            CUresult cuRes = cuCtxPushCurrent(m_CudaCtx);
            if (cuRes != CUDA_SUCCESS) return false;

            // Calculate total height including chroma planes (for NV12: height * 1.5)
            uint32_t chromaHeight = 0;
            switch (bufFmt)
            {
            case NV_ENC_BUFFER_FORMAT_NV12:
            case NV_ENC_BUFFER_FORMAT_YUV420_10BIT:
                chromaHeight = (m_Config.height + 1) / 2; // half height, 1 interleaved plane
                break;
            case NV_ENC_BUFFER_FORMAT_YV12:
            case NV_ENC_BUFFER_FORMAT_IYUV:
                chromaHeight = m_Config.height; // two half-height planes = full height
                break;
            case NV_ENC_BUFFER_FORMAT_YUV444:
            case NV_ENC_BUFFER_FORMAT_YUV444_10BIT:
                chromaHeight = m_Config.height * 2; // two full-height planes
                break;
            default:
                chromaHeight = 0; // ARGB/ABGR — no separate chroma
                break;
            }

            // Width in bytes for allocation
            uint32_t widthInBytes = m_Config.width;
            switch (bufFmt)
            {
            case NV_ENC_BUFFER_FORMAT_YUV420_10BIT:
            case NV_ENC_BUFFER_FORMAT_YUV444_10BIT:
                widthInBytes = m_Config.width * 2;
                break;
            case NV_ENC_BUFFER_FORMAT_ARGB:
            case NV_ENC_BUFFER_FORMAT_ARGB10:
            case NV_ENC_BUFFER_FORMAT_ABGR:
            case NV_ENC_BUFFER_FORMAT_ABGR10:
                widthInBytes = m_Config.width * 4;
                break;
            default:
                widthInBytes = m_Config.width;
                break;
            }

            for (uint32_t i = 0; i < count; i++)
            {
                CUdeviceptr devPtr = 0;
                size_t pitch = 0;

                // cuMemAllocPitch allocates 2D memory with optimal pitch alignment
                // Total height = luma height + chroma height
                cuRes = cuMemAllocPitch(&devPtr, &pitch,
                    widthInBytes, m_Config.height + chromaHeight, 16);
                if (cuRes != CUDA_SUCCESS)
                {
                    // Cleanup already-allocated buffers
                    for (uint32_t j = 0; j < i; j++)
                    {
                        if (m_InputBuffers[j].devPtr != 0)
                            cuMemFree(m_InputBuffers[j].devPtr);
                    }
                    cuCtxPopCurrent(NULL);
                    m_InputBuffers.clear();
                    return false;
                }

                m_InputBuffers[i].devPtr = devPtr;
                m_InputBuffers[i].pitch = static_cast<uint32_t>(pitch);
                m_InputBuffers[i].regPtr = nullptr;
                m_InputBuffers[i].mappedPtr = nullptr;
                m_InputBuffers[i].mapped = false;
            }

            cuCtxPopCurrent(NULL);
        }

        // ── Register each CUDA buffer with NVENC (once, at init) ──
        // NO cuCtxPush/Pop here — NVENC manages the context internally.
        for (uint32_t i = 0; i < count; i++)
        {
            NV_ENC_REGISTER_RESOURCE regRes = {};
            regRes.version = NV_ENC_REGISTER_RESOURCE_VER;
            regRes.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR;
            regRes.resourceToRegister = reinterpret_cast<void*>(m_InputBuffers[i].devPtr);
            regRes.width = m_Config.width;
            regRes.height = m_Config.height;
            regRes.pitch = m_InputBuffers[i].pitch;
            regRes.bufferFormat = bufFmt;
            regRes.bufferUsage = NV_ENC_INPUT_IMAGE;

            NVENCSTATUS status = m_NvEncFn.nvEncRegisterResource(m_Encoder, &regRes);
            if (status != NV_ENC_SUCCESS)
            {
                // Cleanup: unregister already-registered, then free all CUDA memory
                for (uint32_t j = 0; j < i; j++)
                {
                    if (m_InputBuffers[j].regPtr != nullptr)
                        m_NvEncFn.nvEncUnregisterResource(m_Encoder, m_InputBuffers[j].regPtr);
                }
                cuCtxPushCurrent(m_CudaCtx);
                for (uint32_t j = 0; j < count; j++)
                {
                    if (m_InputBuffers[j].devPtr != 0)
                        cuMemFree(m_InputBuffers[j].devPtr);
                }
                cuCtxPopCurrent(NULL);
                m_InputBuffers.clear();
                return false;
            }

            m_InputBuffers[i].regPtr = regRes.registeredResource;
        }

        // ── Allocate bitstream output buffers ──
        m_OutputBuffers.resize(count);

        for (uint32_t i = 0; i < count; i++)
        {
            NV_ENC_CREATE_BITSTREAM_BUFFER createBuf = {};
            createBuf.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;

            NVENCSTATUS status = m_NvEncFn.nvEncCreateBitstreamBuffer(m_Encoder, &createBuf);
            if (status != NV_ENC_SUCCESS) return false;

            m_OutputBuffers[i].ptr = createBuf.bitstreamBuffer;
#ifdef _WIN32
            if (m_AsyncMode)
            {
                HANDLE completionEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (completionEvent == nullptr)
                {
                    std::cerr << "[VideoEncodeEngine] CreateEventW failed for NVENC output "
                              << i << ": " << GetLastError() << "\n";
                    return false;
                }

                NV_ENC_EVENT_PARAMS eventParams = {};
                eventParams.version = NV_ENC_EVENT_PARAMS_VER;
                eventParams.completionEvent = completionEvent;
                status = m_NvEncFn.nvEncRegisterAsyncEvent(m_Encoder, &eventParams);
                if (status != NV_ENC_SUCCESS)
                {
                    std::cerr << "[VideoEncodeEngine] nvEncRegisterAsyncEvent failed for "
                              << "output " << i << ": " << static_cast<int>(status) << "\n";
                    CloseHandle(completionEvent);
                    return false;
                }
                m_OutputBuffers[i].completionEvent = completionEvent;
                m_OutputBuffers[i].eventRegistered = true;
            }
#endif
        }

        m_CurrentInput = 0;
        m_CurrentOutput = 0;
        m_PendingFrames.store(0, std::memory_order_release);
        return true;
    }

    void VideoEncodeEngine::UnmapInput(uint32_t slot)
    {
        std::lock_guard<std::mutex> asyncLock(m_AsyncBufferGuard);
        if (!m_ZeroCopyInput && m_InputBuffers.empty()) return;
        RegisteredInput& input = m_ZeroCopyInput ? m_ExternalInput
                                                 : m_InputBuffers[slot % m_InputBuffers.size()];
        if (input.mapped && input.mappedPtr != nullptr)
        {
            m_NvEncFn.nvEncUnmapInputResource(m_Encoder, input.mappedPtr);
            input.mappedPtr = nullptr;
            input.mapped = false;
        }
    }

    void VideoEncodeEngine::DrainPendingFrames()
    {
        if (!m_Initialized || m_Encoder == nullptr) return;

        // Drain pending frames before destroying their event, bitstream and
        // input-resource handles. Reuse GetEncodedFrame so Windows async mode
        // waits for the registered completion event and releases the matching
        // input mapping in exactly the same order as normal output delivery.
        uint32_t drainRetries = 0;
        while (m_PendingFrames.load(std::memory_order_acquire) > 0)
        {
            std::vector<uint8_t> discarded;
            npts discardedPts = 0;
            transport_common::VideoFrame::SubframeType discardedType =
                transport_common::VideoFrame::SubframeType::UNKNOWN;
            if (GetEncodedFrame(discarded, discardedPts, discardedType))
            {
                drainRetries = 0;
                continue;
            }

            // 100 ms is already spent waiting on a Windows completion event;
            // retry a bounded number of times rather than tearing down a
            // resource NVENC may still own.
            if (++drainRetries >= 50)
            {
                std::cerr << "[VideoEncodeEngine] timed out draining "
                          << m_PendingFrames.load(std::memory_order_acquire)
                          << " NVENC output buffer(s) during teardown\n";
                break;
            }
#ifdef _WIN32
            Sleep(1);
#endif
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DestroyBuffers — unregister NVENC resources, then free CUDA memory
    //
    // Matches NVIDIA's official NvEncoderCuda::ReleaseCudaResources() pattern:
    //   1. Unmap inputs a timed-out DrainPendingFrames() left mapped
    //   2. Unregister all input resources via nvEncUnregisterResource
    //   3. Destroy bitstream output buffers
    //   4. cuCtxPushCurrent → cuMemFree each buffer → cuCtxPopCurrent
    // ─────────────────────────────────────────────────────────────────────────

    void VideoEncodeEngine::DestroyBuffers()
    {
        if (m_Encoder == nullptr) return;

        // A drain that timed out leaves inputs mapped. They must be unmapped before
        // they are unregistered (Programming Guide §5.3;
        // NvEncoder::UnregisterInputResources).
        const uint32_t inputSlots = m_ZeroCopyInput ? 1u : static_cast<uint32_t>(m_InputBuffers.size());
        for (uint32_t slot = 0; slot < inputSlots; ++slot)
        {
            UnmapInput(slot);
        }

        // ── Unregister all input resources (NVENC side) ──
        // NO cuCtxPush/Pop — NVENC manages context internally.
        for (auto& input : m_InputBuffers)
        {
            if (input.regPtr != nullptr)
            {
                m_NvEncFn.nvEncUnregisterResource(m_Encoder, input.regPtr);
                input.regPtr = nullptr;
            }
        }

        // Phase 1 zero-copy: unregister the external buffer registration. The
        // CUDA memory is owned by the caller (e.g. AVStreamer::m_OwnedCudaBuffer),
        // so we only release the NVENC registration — we do NOT cuMemFree it.
        if (m_ExternalInput.regPtr != nullptr)
        {
            m_NvEncFn.nvEncUnregisterResource(m_Encoder, m_ExternalInput.regPtr);
            m_ExternalInput.regPtr = nullptr;
            m_ExternalInput.devPtr = 0;
            m_ExternalInput.pitch = 0;
        }

        // ── Destroy bitstream output buffers ──
        for (auto& buf : m_OutputBuffers)
        {
#ifdef _WIN32
            if (buf.eventRegistered && buf.completionEvent != nullptr)
            {
                NV_ENC_EVENT_PARAMS eventParams = {};
                eventParams.version = NV_ENC_EVENT_PARAMS_VER;
                eventParams.completionEvent = buf.completionEvent;
                const NVENCSTATUS eventStatus =
                    m_NvEncFn.nvEncUnregisterAsyncEvent(m_Encoder, &eventParams);
                if (eventStatus != NV_ENC_SUCCESS)
                {
                    std::cerr << "[VideoEncodeEngine] nvEncUnregisterAsyncEvent failed: "
                              << static_cast<int>(eventStatus) << "\n";
                }
                CloseHandle(static_cast<HANDLE>(buf.completionEvent));
                buf.completionEvent = nullptr;
                buf.eventRegistered = false;
            }
#endif
            if (buf.ptr != nullptr)
            {
                m_NvEncFn.nvEncDestroyBitstreamBuffer(m_Encoder, buf.ptr);
                buf.ptr = nullptr;
            }
        }
        m_OutputBuffers.clear();

        // ── Free CUDA device memory ──
        // cuCtxPush/Pop around CUDA memory deallocation only,
        // matching NvEncoderCuda::ReleaseCudaResources() exactly.
        if (m_CudaCtx != nullptr && !m_InputBuffers.empty())
        {
            cuCtxPushCurrent(m_CudaCtx);
            for (auto& input : m_InputBuffers)
            {
                if (input.devPtr != 0)
                {
                    cuMemFree(input.devPtr);
                    input.devPtr = 0;
                }
            }
            cuCtxPopCurrent(NULL);
        }
        m_InputBuffers.clear();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // EnsureExternalInputRegistered — Phase 1 zero-copy
    //
    // Registers the caller-owned CUDA buffer with NVENC so SubmitFrame can encode
    // from it directly. The caller (AVStreamer) reuses a single buffer that is
    // only reallocated on resolution change, so we register once and reuse. When
    // the pointer or pitch changes (realloc), we unregister the old handle and
    // register the new one. The underlying memory is owned by the caller — this
    // function never allocates or frees it.
    //
    // Standard NvEncRegisterResource(CUDADEVICEPTR) usage per NVENC PG §10.
    // ─────────────────────────────────────────────────────────────────────────

    bool VideoEncodeEngine::EnsureExternalInputRegistered(CUdeviceptr ptr, uint32_t pitch)
    {
        if (ptr == 0) return false;

        // Already registered for this exact buffer — reuse.
        if (m_ExternalInput.regPtr != nullptr &&
            m_ExternalInput.devPtr == ptr &&
            m_ExternalInput.pitch == pitch)
        {
            return true;
        }

        // Buffer changed (first frame or realloc on resolution change) —
        // release the stale registration before registering the new pointer.
        if (m_ExternalInput.regPtr != nullptr)
        {
            m_NvEncFn.nvEncUnregisterResource(m_Encoder, m_ExternalInput.regPtr);
            m_ExternalInput.regPtr = nullptr;
            m_ExternalInput.devPtr = 0;
            m_ExternalInput.pitch = 0;
        }

        NV_ENC_REGISTER_RESOURCE regRes = {};
        regRes.version = NV_ENC_REGISTER_RESOURCE_VER;
        regRes.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR;
        regRes.resourceToRegister = reinterpret_cast<void*>(ptr);
        regRes.width = m_Config.width;
        regRes.height = m_Config.height;
        regRes.pitch = pitch;
        regRes.bufferFormat = ToNvEncBufferFormat(m_Config.inputFormat);
        regRes.bufferUsage = NV_ENC_INPUT_IMAGE;

        NVENCSTATUS status = m_NvEncFn.nvEncRegisterResource(m_Encoder, &regRes);
        if (status != NV_ENC_SUCCESS)
        {
            std::cerr << "[VideoEncodeEngine] EnsureExternalInputRegistered: "
                      << "nvEncRegisterResource FAILED: " << static_cast<int>(status) << "\n";
            return false;
        }

        m_ExternalInput.regPtr = regRes.registeredResource;
        m_ExternalInput.devPtr = ptr;
        m_ExternalInput.pitch = pitch;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Static helpers
    // ─────────────────────────────────────────────────────────────────────────

    uint64_t VideoEncodeEngine::AlignValue(uint64_t value, uint64_t alignment)
    {
        return ((value + (alignment - 1)) & ~(alignment - 1));
    }

    NV_ENC_BUFFER_FORMAT VideoEncodeEngine::ToNvEncBufferFormat(PixelFormat fmt)
    {
        switch (fmt)
        {
        case PixelFormat::NV12:         return NV_ENC_BUFFER_FORMAT_NV12;
        case PixelFormat::YV12:         return NV_ENC_BUFFER_FORMAT_YV12;
        case PixelFormat::IYUV:         return NV_ENC_BUFFER_FORMAT_IYUV;
        case PixelFormat::YUV444:       return NV_ENC_BUFFER_FORMAT_YUV444;
        case PixelFormat::YUV420_10BIT: return NV_ENC_BUFFER_FORMAT_YUV420_10BIT;
        case PixelFormat::YUV444_10BIT: return NV_ENC_BUFFER_FORMAT_YUV444_10BIT;
        case PixelFormat::ARGB:         return NV_ENC_BUFFER_FORMAT_ARGB;
        case PixelFormat::ARGB10:       return NV_ENC_BUFFER_FORMAT_ARGB10;
        case PixelFormat::ABGR:         return NV_ENC_BUFFER_FORMAT_ABGR;
        case PixelFormat::ABGR10:       return NV_ENC_BUFFER_FORMAT_ABGR10;
        default:                        return NV_ENC_BUFFER_FORMAT_NV12;
        }
    }

    void VideoEncodeEngine::DescribeSdrRgbInput(NV_ENC_CONFIG_H264_VUI_PARAMETERS& vui)
    {
        vui.videoSignalTypePresentFlag   = 1;
        vui.videoFormat                  = NV_ENC_VUI_VIDEO_FORMAT_UNSPECIFIED;
        vui.colourDescriptionPresentFlag = 1;
        // Known: a Windows SDR desktop, and our scRGB->SDR shader, are sRGB.
        vui.colourPrimaries              = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
        vui.transferCharacteristics      = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_SRGB;
        // Inferred: NVIDIA documents neither the matrix nor the range of the RGB
        // conversion. Its AppEncDec sample encodes BGRA unlabelled and converts the
        // result back with BT.709 limited range (ColorSpace.cu, GetConstants).
        // To verify, decode a recorded pure red (255,0,0) frame without conversion:
        // Y/Cb/Cr is 63/102/240 for BT.709 limited, 81/90/240 for BT.601 limited.
        vui.colourMatrix                 = NV_ENC_VUI_MATRIX_COEFFS_BT709;
        vui.videoFullRangeFlag           = 0;
    }

    NV_ENC_PARAMS_RC_MODE VideoEncodeEngine::ToNvEncRCMode(RateControlMode mode)
    {
        switch (mode)
        {
        case RateControlMode::CONSTQP:        return NV_ENC_PARAMS_RC_CONSTQP;
        case RateControlMode::VBR:            return NV_ENC_PARAMS_RC_VBR;
        case RateControlMode::CBR:            return NV_ENC_PARAMS_RC_CBR;
        case RateControlMode::TARGET_QUALITY: return NV_ENC_PARAMS_RC_VBR;
        default:                              return NV_ENC_PARAMS_RC_CBR;
        }
    }

} // namespace nsdk::video
