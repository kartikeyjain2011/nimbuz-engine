/*
 * NimbusStream Capture Pipeline Test
 * ===================================
 * Self-contained test: NvFBC capture → NVENC encode → raw UDP stream
 *
 * Tests the full GPU capture-to-encode pipeline on NVIDIA L40S:
 *   1. CUDA driver API init (cuInit, cuCtxCreate)
 *   2. NvFBC framebuffer capture to CUDA surface (zero-copy)
 *   3. NVENC H.264/HEVC hardware encode from CUDA surface (zero-copy)
 *   4. Raw UDP output (H.264 NAL units, no RTP framing)
 *
 * Usage:
 *   DISPLAY=:1 ./nimbus-capture-test [options]
 *
 * Options:
 *   --codec h264|hevc     Codec (default: h264)
 *   --fps 60              Target FPS (default: 60)
 *   --bitrate 10000000    Bitrate in bps (default: 10 Mbps)
 *   --frames 300          Frames to capture (default: 300 = 5s@60fps)
 *   --udp host:port       UDP destination (default: none, file output)
 *   --output file.h264    Output file (default: /tmp/capture_test.h264)
 *
 * Build:
 *   g++ -std=c++17 -O2 -o nimbus-capture-test nimbus-capture-test.cpp \
 *       -I/usr/local/cuda/include -I/tmp \
 *       -ldl -lpthread -lX11
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <chrono>
#include <string>
#include <vector>
#include <algorithm>
#include <atomic>
#include <csignal>

// System
#include <dlfcn.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <X11/Xlib.h>

// CUDA Driver API (loaded dynamically via libcuda.so)
#include <cuda.h>

// NvFBC (loaded dynamically via libnvidia-fbc.so.1)
#include <NvFBC.h>

// NVENC (loaded dynamically via libnvidia-encode.so.1)
#include <nvEncodeAPI.h>

// ─── Helpers ─────────────────────────────────────────────────────────────────

#define LOG(fmt, ...) fprintf(stderr, "[nimbus-test] " fmt "\n", ##__VA_ARGS__)
#define DIE(fmt, ...) do { LOG("FATAL: " fmt, ##__VA_ARGS__); exit(1); } while(0)

#define CUDA_CHECK(call) do { \
    CUresult _r = (call); \
    if (_r != CUDA_SUCCESS) { \
        const char* _e = nullptr; \
        cuGetErrorString(_r, &_e); \
        DIE("%s failed: %s (%d)", #call, _e ? _e : "unknown", (int)_r); \
    } \
} while(0)

#define NVENC_CHECK(call) do { \
    NVENCSTATUS _s = (call); \
    if (_s != NV_ENC_SUCCESS) { \
        DIE("%s failed: NVENC status %d", #call, (int)_s); \
    } \
} while(0)

static std::atomic<bool> g_stop{false};
static void sigHandler(int) { g_stop.store(true); }

using SteadyClock = std::chrono::steady_clock;
using TimePoint = SteadyClock::time_point;

static double msElapsed(TimePoint start, TimePoint end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

// ─── Config ──────────────────────────────────────────────────────────────────

struct Config {
    std::string codec       = "h264";
    int         fps         = 60;
    int64_t     bitrate     = 10000000;  // 10 Mbps
    int         frames      = 300;       // 5 seconds @ 60fps
    std::string udpDest;                 // "host:port" or empty
    std::string outputFile  = "/tmp/capture_test.h264";
    int         width       = 0;         // 0 = auto from display
    int         height      = 0;
};

static Config parseArgs(int argc, char** argv) {
    Config c;
    for (int i = 1; i < argc; ++i) {
        std::string a(argv[i]);
        auto next = [&]() -> std::string {
            return (i + 1 < argc) ? std::string(argv[++i]) : "";
        };
        if (a == "--codec")     c.codec = next();
        else if (a == "--fps")  c.fps = std::stoi(next());
        else if (a == "--bitrate") c.bitrate = std::stoll(next());
        else if (a == "--frames")  c.frames = std::stoi(next());
        else if (a == "--udp")     c.udpDest = next();
        else if (a == "--output")  c.outputFile = next();
        else if (a == "--width")   c.width = std::stoi(next());
        else if (a == "--height")  c.height = std::stoi(next());
        else if (a == "--help" || a == "-h") {
            printf("Usage: nimbus-capture-test [--codec h264|hevc] [--fps N] "
                   "[--bitrate N] [--frames N] [--udp host:port] [--output file]\n");
            exit(0);
        }
    }
    return c;
}

// ─── NvFBC Dynamic Loading ───────────────────────────────────────────────────

static NVFBC_API_FUNCTION_LIST g_nvfbc = {};

static void loadNvFBC() {
    void* lib = dlopen("libnvidia-fbc.so.1", RTLD_NOW);
    if (!lib) DIE("dlopen(libnvidia-fbc.so.1): %s", dlerror());

    typedef NVFBCSTATUS (*NvFBCCreateInstance_t)(NVFBC_API_FUNCTION_LIST*);
    auto createInstance = (NvFBCCreateInstance_t)dlsym(lib, "NvFBCCreateInstance");
    if (!createInstance) DIE("dlsym(NvFBCCreateInstance): %s", dlerror());

    memset(&g_nvfbc, 0, sizeof(g_nvfbc));
    g_nvfbc.dwVersion = NVFBC_VERSION;

    NVFBCSTATUS st = createInstance(&g_nvfbc);
    if (st != NVFBC_SUCCESS) DIE("NvFBCCreateInstance failed: %d", (int)st);

    LOG("NvFBC loaded successfully");
}

// ─── NVENC Dynamic Loading ───────────────────────────────────────────────────

static NV_ENCODE_API_FUNCTION_LIST g_nvenc = {};

static void loadNVENC() {
    void* lib = dlopen("libnvidia-encode.so.1", RTLD_NOW);
    if (!lib) DIE("dlopen(libnvidia-encode.so.1): %s", dlerror());

    typedef NVENCSTATUS (*NvEncodeAPICreateInstance_t)(NV_ENCODE_API_FUNCTION_LIST*);
    auto createInstance = (NvEncodeAPICreateInstance_t)dlsym(lib, "NvEncodeAPICreateInstance");
    if (!createInstance) DIE("dlsym(NvEncodeAPICreateInstance): %s", dlerror());

    memset(&g_nvenc, 0, sizeof(g_nvenc));
    g_nvenc.version = NV_ENCODE_API_FUNCTION_LIST_VER;

    NVENCSTATUS st = createInstance(&g_nvenc);
    if (st != NV_ENC_SUCCESS) DIE("NvEncodeAPICreateInstance failed: %d", (int)st);

    LOG("NVENC loaded successfully");
}

// ─── UDP Output ──────────────────────────────────────────────────────────────

struct UDPSender {
    int fd = -1;
    struct sockaddr_in addr = {};

    bool init(const std::string& hostPort) {
        if (hostPort.empty()) return false;
        auto colon = hostPort.rfind(':');
        if (colon == std::string::npos) return false;

        std::string host = hostPort.substr(0, colon);
        int port = std::stoi(hostPort.substr(colon + 1));

        fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return false;

        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        inet_pton(AF_INET, host.c_str(), &addr.sin_addr);

        LOG("UDP sender: %s:%d", host.c_str(), port);
        return true;
    }

    void send(const void* data, size_t len) {
        if (fd < 0) return;
        // Fragment into 1400-byte chunks for MTU safety
        const uint8_t* p = (const uint8_t*)data;
        while (len > 0) {
            size_t chunk = std::min(len, (size_t)1400);
            sendto(fd, p, chunk, 0, (struct sockaddr*)&addr, sizeof(addr));
            p += chunk;
            len -= chunk;
        }
    }

    ~UDPSender() { if (fd >= 0) close(fd); }
};

// ─── Main Pipeline ───────────────────────────────────────────────────────────

int main(int argc, char** argv) {
    Config cfg = parseArgs(argc, argv);

    signal(SIGINT, sigHandler);
    signal(SIGTERM, sigHandler);

    LOG("=== NimbusStream Capture Pipeline Test ===");
    LOG("Codec: %s, FPS: %d, Bitrate: %lld bps, Frames: %d",
        cfg.codec.c_str(), cfg.fps, (long long)cfg.bitrate, cfg.frames);

    // ── Step 1: X11 Display ──────────────────────────────────────────────
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) DIE("Cannot open X11 display. Set DISPLAY env var.");

    Screen* screen = DefaultScreenOfDisplay(dpy);
    int screenW = WidthOfScreen(screen);
    int screenH = HeightOfScreen(screen);
    LOG("X11 display: %s (%dx%d)", DisplayString(dpy), screenW, screenH);

    if (cfg.width == 0) cfg.width = screenW;
    if (cfg.height == 0) cfg.height = screenH;

    // ── Step 2: CUDA Init ────────────────────────────────────────────────
    CUDA_CHECK(cuInit(0));

    int deviceCount = 0;
    CUDA_CHECK(cuDeviceGetCount(&deviceCount));
    if (deviceCount == 0) DIE("No CUDA devices found");

    CUdevice cuDevice;
    CUDA_CHECK(cuDeviceGet(&cuDevice, 0));

    char deviceName[256];
    CUDA_CHECK(cuDeviceGetName(deviceName, sizeof(deviceName), cuDevice));
    LOG("CUDA device: %s", deviceName);

    CUcontext cuCtx;
    CUDA_CHECK(cuCtxCreate(&cuCtx, CU_CTX_SCHED_BLOCKING_SYNC, cuDevice));
    LOG("CUDA context created");

    // ── Step 3: NvFBC Capture Session ────────────────────────────────────
    loadNvFBC();

    NVFBC_SESSION_HANDLE fbcHandle = 0;
    {
        NVFBC_CREATE_HANDLE_PARAMS createParams = {};
        createParams.dwVersion = NVFBC_CREATE_HANDLE_PARAMS_VER;
        // Let NvFBC create and manage its own GLX context (official SDK pattern)
        // Do NOT set bExternallyManagedContext — default NVFBC_FALSE is correct

        NVFBCSTATUS st = g_nvfbc.nvFBCCreateHandle(&fbcHandle, &createParams);
        if (st != NVFBC_SUCCESS) {
            const char* err = g_nvfbc.nvFBCGetLastErrorStr(fbcHandle);
            DIE("nvFBCCreateHandle failed: %d (%s)", (int)st, err ? err : "unknown");
        }
    }
    LOG("NvFBC handle created");

    // Get status to verify capture is available
    {
        NVFBC_GET_STATUS_PARAMS statusParams = {};
        statusParams.dwVersion = NVFBC_GET_STATUS_PARAMS_VER;
        NVFBCSTATUS st = g_nvfbc.nvFBCGetStatus(fbcHandle, &statusParams);
        if (st != NVFBC_SUCCESS) {
            const char* err = g_nvfbc.nvFBCGetLastErrorStr(fbcHandle);
            DIE("nvFBCGetStatus failed: %d (%s)", (int)st, err ? err : "unknown");
        }
        LOG("NvFBC status: capture possible=%d, can create=%d, screens=%d, size=%dx%d",
            statusParams.bIsCapturePossible, statusParams.bCanCreateNow,
            statusParams.dwOutputNum,
            statusParams.screenSize.w, statusParams.screenSize.h);

        if (!statusParams.bIsCapturePossible)
            DIE("NvFBC capture not possible on this system");
        if (!statusParams.bCanCreateNow)
            DIE("Cannot create capture session right now");

        // Use actual screen size if available
        if (statusParams.screenSize.w > 0 && statusParams.screenSize.h > 0) {
            cfg.width = statusParams.screenSize.w;
            cfg.height = statusParams.screenSize.h;
        }
    }

    // Create capture session with CUDA output (matching official NvFBCCUDAAsync sample)
    {
        NVFBC_CREATE_CAPTURE_SESSION_PARAMS captureParams = {};
        captureParams.dwVersion = NVFBC_CREATE_CAPTURE_SESSION_PARAMS_VER;
        captureParams.eCaptureType = NVFBC_CAPTURE_SHARED_CUDA;
        captureParams.bWithCursor = NVFBC_TRUE;
        captureParams.frameSize.w = cfg.width;
        captureParams.frameSize.h = cfg.height;
        captureParams.eTrackingType = NVFBC_TRACKING_SCREEN;

        NVFBCSTATUS st = g_nvfbc.nvFBCCreateCaptureSession(fbcHandle, &captureParams);
        if (st != NVFBC_SUCCESS) {
            const char* err = g_nvfbc.nvFBCGetLastErrorStr(fbcHandle);
            DIE("nvFBCCreateCaptureSession failed: %d (%s)", (int)st, err ? err : "unknown");
        }
    }
    LOG("NvFBC capture session: %dx%d CUDA output", cfg.width, cfg.height);

    // Setup CUDA capture
    NVFBC_TOCUDA_SETUP_PARAMS cudaSetup = {};
    cudaSetup.dwVersion = NVFBC_TOCUDA_SETUP_PARAMS_VER;
    cudaSetup.eBufferFormat = NVFBC_BUFFER_FORMAT_NV12;
    {
        NVFBCSTATUS st = g_nvfbc.nvFBCToCudaSetUp(fbcHandle, &cudaSetup);
        if (st != NVFBC_SUCCESS) {
            const char* err = g_nvfbc.nvFBCGetLastErrorStr(fbcHandle);
            DIE("nvFBCToCudaSetUp failed: %d (%s)", (int)st, err ? err : "unknown");
        }
    }
    LOG("NvFBC CUDA setup complete (NV12 format)");

    // ── Step 4: NVENC Encoder ────────────────────────────────────────────
    loadNVENC();

    void* encoder = nullptr;
    {
        NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS sessionParams = {};
        sessionParams.version = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
        sessionParams.deviceType = NV_ENC_DEVICE_TYPE_CUDA;
        sessionParams.device = (void*)cuCtx;
        sessionParams.apiVersion = NVENCAPI_VERSION;

        NVENC_CHECK(g_nvenc.nvEncOpenEncodeSessionEx(&sessionParams, &encoder));
    }
    LOG("NVENC session opened");

    // Select codec GUID
    bool useHEVC = (cfg.codec == "hevc" || cfg.codec == "h265");
    GUID codecGUID = useHEVC ? NV_ENC_CODEC_HEVC_GUID : NV_ENC_CODEC_H264_GUID;

    // Get preset config
    NV_ENC_PRESET_CONFIG presetConfig = {};
    presetConfig.version = NV_ENC_PRESET_CONFIG_VER;
    presetConfig.presetCfg.version = NV_ENC_CONFIG_VER;
    NVENC_CHECK(g_nvenc.nvEncGetEncodePresetConfigEx(encoder, codecGUID,
        NV_ENC_PRESET_P1_GUID, NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY, &presetConfig));

    // Initialize encoder
    NV_ENC_INITIALIZE_PARAMS initParams = {};
    initParams.version = NV_ENC_INITIALIZE_PARAMS_VER;
    initParams.encodeGUID = codecGUID;
    initParams.presetGUID = NV_ENC_PRESET_P1_GUID;
    initParams.tuningInfo = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
    initParams.encodeWidth = cfg.width;
    initParams.encodeHeight = cfg.height;
    initParams.darWidth = cfg.width;
    initParams.darHeight = cfg.height;
    initParams.frameRateNum = cfg.fps;
    initParams.frameRateDen = 1;
    initParams.enablePTD = 1;
    initParams.maxEncodeWidth = cfg.width;
    initParams.maxEncodeHeight = cfg.height;

    NV_ENC_CONFIG encConfig = presetConfig.presetCfg;
    encConfig.version = NV_ENC_CONFIG_VER;

    // Rate control: CBR for streaming
    encConfig.rcParams.rateControlMode = NV_ENC_PARAMS_RC_CBR;
    encConfig.rcParams.averageBitRate = (uint32_t)cfg.bitrate;
    encConfig.rcParams.maxBitRate = (uint32_t)cfg.bitrate;
    encConfig.rcParams.vbvBufferSize = (uint32_t)(cfg.bitrate / cfg.fps); // Single-frame VBV
    encConfig.rcParams.vbvInitialDelay = encConfig.rcParams.vbvBufferSize;
    encConfig.rcParams.enableAQ = 1;

    // Standard IDR-based GOP (2s at 60fps)
    encConfig.gopLength = 120;
    encConfig.frameIntervalP = 1; // No B-frames

    if (useHEVC) {
        encConfig.encodeCodecConfig.hevcConfig.repeatSPSPPS = 1;
        encConfig.encodeCodecConfig.hevcConfig.idrPeriod = 120;
    } else {
        encConfig.encodeCodecConfig.h264Config.repeatSPSPPS = 1;
        encConfig.encodeCodecConfig.h264Config.idrPeriod = 120;
    }

    initParams.encodeConfig = &encConfig;

    NVENC_CHECK(g_nvenc.nvEncInitializeEncoder(encoder, &initParams));
    LOG("NVENC encoder initialized: %s %dx%d @ %dfps, %lld bps CBR",
        useHEVC ? "HEVC" : "H.264", cfg.width, cfg.height, cfg.fps, (long long)cfg.bitrate);

    // Register CUDA resource for NvFBC → NVENC zero-copy
    // We'll register the NvFBC output CUdeviceptr as an NVENC input resource
    // after the first capture (since we need the actual pointer)

    // Allocate output bitstream buffer
    NV_ENC_CREATE_BITSTREAM_BUFFER bitstreamBuf = {};
    bitstreamBuf.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
    NVENC_CHECK(g_nvenc.nvEncCreateBitstreamBuffer(encoder, &bitstreamBuf));

    // ── Step 5: Output Setup ─────────────────────────────────────────────
    UDPSender udp;
    bool hasUDP = udp.init(cfg.udpDest);

    FILE* outFile = nullptr;
    if (!hasUDP) {
        outFile = fopen(cfg.outputFile.c_str(), "wb");
        if (!outFile) DIE("Cannot open output file: %s", cfg.outputFile.c_str());
        LOG("Output: %s", cfg.outputFile.c_str());
    }

    // ── Step 6: Capture-Encode Loop ──────────────────────────────────────
    LOG("Starting capture loop: %d frames...", cfg.frames);

    NV_ENC_REGISTER_RESOURCE regResource = {};
    NV_ENC_MAP_INPUT_RESOURCE mapResource = {};
    bool resourceRegistered = false;
    CUdeviceptr firstCuFrame = 0;  // Track if pointer changes between grabs

    double totalCaptureMs = 0, totalEncodeMs = 0, totalWriteMs = 0;
    int64_t totalBytes = 0;
    int capturedFrames = 0;

    auto loopStart = SteadyClock::now();

    for (int frame = 0; frame < cfg.frames && !g_stop.load(); ++frame) {
        // ── Capture ──
        auto t0 = SteadyClock::now();

        NVFBC_TOCUDA_GRAB_FRAME_PARAMS grabParams = {};
        grabParams.dwVersion = NVFBC_TOCUDA_GRAB_FRAME_PARAMS_VER;
        grabParams.dwFlags = NVFBC_TOCUDA_GRAB_FLAGS_NOWAIT | NVFBC_TOCUDA_GRAB_FLAGS_FORCE_REFRESH;

        NVFBC_FRAME_GRAB_INFO grabInfo = {};
        grabParams.pFrameGrabInfo = &grabInfo;

        CUdeviceptr cuFrame = 0;
        grabParams.pCUDADeviceBuffer = &cuFrame;

        NVFBCSTATUS fbcSt = g_nvfbc.nvFBCToCudaGrabFrame(fbcHandle, &grabParams);
        if (fbcSt != NVFBC_SUCCESS) {
            if (fbcSt == NVFBC_ERR_MUST_RECREATE) {
                LOG("NvFBC: must recreate session (display mode change?)");
                break;
            }
            const char* err = g_nvfbc.nvFBCGetLastErrorStr(fbcHandle);
            LOG("Frame %d: nvFBCToCudaGrabFrame failed: %d (%s)", frame, (int)fbcSt, err ? err : "");
            continue;
        }

        auto t1 = SteadyClock::now();
        totalCaptureMs += msElapsed(t0, t1);

        // Log first frame details for debugging
        if (frame == 0) {
            LOG("First frame: %dx%d, %u bytes, new=%d, cuPtr=0x%llx",
                grabInfo.dwWidth, grabInfo.dwHeight, grabInfo.dwByteSize,
                grabInfo.bIsNewFrame, (unsigned long long)cuFrame);
            firstCuFrame = cuFrame;
        }

        // Verify pointer stability (NvFBC should reuse the same buffer)
        if (cuFrame != firstCuFrame && firstCuFrame != 0) {
            LOG("WARNING: NvFBC CUdeviceptr changed! 0x%llx -> 0x%llx (frame %d)",
                (unsigned long long)firstCuFrame, (unsigned long long)cuFrame, frame);
            // Need to re-register with NVENC
            if (resourceRegistered) {
                g_nvenc.nvEncUnregisterResource(encoder, regResource.registeredResource);
                resourceRegistered = false;
            }
            firstCuFrame = cuFrame;
        }

        // ── Register CUDA resource with NVENC (first frame, or after pointer change) ──
        if (!resourceRegistered && cuFrame != 0) {
            memset(&regResource, 0, sizeof(regResource));
            regResource.version = NV_ENC_REGISTER_RESOURCE_VER;
            regResource.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR;
            regResource.resourceToRegister = (void*)cuFrame;
            regResource.width = grabInfo.dwWidth;
            regResource.height = grabInfo.dwHeight;
            // NV12 pitch: for CUDA capture, pitch = width (NvFBC allocates tightly packed)
            regResource.pitch = grabInfo.dwWidth;
            regResource.bufferFormat = NV_ENC_BUFFER_FORMAT_NV12;
            regResource.bufferUsage = NV_ENC_INPUT_IMAGE;

            NVENCSTATUS encSt = g_nvenc.nvEncRegisterResource(encoder, &regResource);
            if (encSt != NV_ENC_SUCCESS) {
                LOG("nvEncRegisterResource failed: %d (ptr=0x%llx, %dx%d, pitch=%d)",
                    (int)encSt, (unsigned long long)cuFrame,
                    grabInfo.dwWidth, grabInfo.dwHeight, grabInfo.dwWidth);
                continue;
            }
            resourceRegistered = true;
            LOG("NVENC resource registered: ptr=0x%llx, %dx%d, pitch=%d",
                (unsigned long long)cuFrame, grabInfo.dwWidth, grabInfo.dwHeight, grabInfo.dwWidth);
        }

        // ── Encode ──
        auto t2 = SteadyClock::now();

        NV_ENC_PIC_PARAMS picParams = {};
        picParams.version = NV_ENC_PIC_PARAMS_VER;
        picParams.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
        picParams.outputBitstream = bitstreamBuf.bitstreamBuffer;
        picParams.inputWidth = grabInfo.dwWidth;
        picParams.inputHeight = grabInfo.dwHeight;
        picParams.inputPitch = grabInfo.dwWidth;
        picParams.frameIdx = frame;
        picParams.inputTimeStamp = frame;

        if (resourceRegistered) {
            // Map the registered resource
            memset(&mapResource, 0, sizeof(mapResource));
            mapResource.version = NV_ENC_MAP_INPUT_RESOURCE_VER;
            mapResource.registeredResource = regResource.registeredResource;
            NVENCSTATUS mapSt = g_nvenc.nvEncMapInputResource(encoder, &mapResource);
            if (mapSt != NV_ENC_SUCCESS) {
                LOG("Frame %d: nvEncMapInputResource failed: %d", frame, (int)mapSt);
                continue;
            }
            picParams.inputBuffer = mapResource.mappedResource;
            picParams.bufferFmt = mapResource.mappedBufferFmt;
        } else {
            // Fallback: skip this frame
            LOG("Frame %d: no registered resource, skipping encode", frame);
            continue;
        }

        picParams.inputWidth = grabInfo.dwWidth;
        picParams.inputHeight = grabInfo.dwHeight;
        picParams.inputPitch = grabInfo.dwWidth;

        // Force IDR on first frame
        if (frame == 0) {
            picParams.encodePicFlags = NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;
        }

        NVENCSTATUS encSt = g_nvenc.nvEncEncodePicture(encoder, &picParams);

        // Unmap resource (must unmap the mappedResource, not the struct)
        if (resourceRegistered) {
            g_nvenc.nvEncUnmapInputResource(encoder, mapResource.mappedResource);
        }

        if (encSt != NV_ENC_SUCCESS) {
            LOG("Frame %d: nvEncEncodePicture failed: %d", frame, (int)encSt);
            continue;
        }

        // Lock bitstream output
        NV_ENC_LOCK_BITSTREAM lockParams = {};
        lockParams.version = NV_ENC_LOCK_BITSTREAM_VER;
        lockParams.outputBitstream = bitstreamBuf.bitstreamBuffer;

        NVENC_CHECK(g_nvenc.nvEncLockBitstream(encoder, &lockParams));

        auto t3 = SteadyClock::now();
        totalEncodeMs += msElapsed(t2, t3);

        // ── Output ──
        auto t4 = SteadyClock::now();

        size_t bitstreamSize = lockParams.bitstreamSizeInBytes;
        void* bitstreamData = lockParams.bitstreamBufferPtr;

        if (hasUDP) {
            udp.send(bitstreamData, bitstreamSize);
        } else if (outFile) {
            fwrite(bitstreamData, 1, bitstreamSize, outFile);
        }

        totalBytes += bitstreamSize;

        NVENC_CHECK(g_nvenc.nvEncUnlockBitstream(encoder, bitstreamBuf.bitstreamBuffer));

        auto t5 = SteadyClock::now();
        totalWriteMs += msElapsed(t4, t5);

        capturedFrames++;

        // Progress every 60 frames
        if ((frame + 1) % 60 == 0) {
            LOG("Frame %d/%d: capture=%.1fms encode=%.1fms size=%zu bytes",
                frame + 1, cfg.frames,
                msElapsed(t0, t1), msElapsed(t2, t3), bitstreamSize);
        }
    }

    auto loopEnd = SteadyClock::now();
    double totalMs = msElapsed(loopStart, loopEnd);

    // ── Results ──────────────────────────────────────────────────────────
    LOG("");
    LOG("=== Results ===");
    LOG("Frames captured:  %d / %d", capturedFrames, cfg.frames);
    LOG("Total time:       %.1f ms (%.1f fps actual)", totalMs,
        capturedFrames > 0 ? (capturedFrames * 1000.0 / totalMs) : 0.0);
    LOG("Avg capture:      %.2f ms/frame", capturedFrames > 0 ? totalCaptureMs / capturedFrames : 0.0);
    LOG("Avg encode:       %.2f ms/frame", capturedFrames > 0 ? totalEncodeMs / capturedFrames : 0.0);
    LOG("Avg write:        %.2f ms/frame", capturedFrames > 0 ? totalWriteMs / capturedFrames : 0.0);
    LOG("Total output:     %lld bytes (%.1f KB/frame avg)",
        (long long)totalBytes, capturedFrames > 0 ? (double)totalBytes / capturedFrames / 1024.0 : 0.0);
    LOG("Avg bitrate:      %.1f Mbps",
        totalMs > 0 ? (totalBytes * 8.0 / (totalMs / 1000.0) / 1000000.0) : 0.0);

    // ── Cleanup ──────────────────────────────────────────────────────────
    if (outFile) fclose(outFile);

    if (resourceRegistered) {
        g_nvenc.nvEncUnregisterResource(encoder, regResource.registeredResource);
    }
    g_nvenc.nvEncDestroyBitstreamBuffer(encoder, bitstreamBuf.bitstreamBuffer);
    g_nvenc.nvEncDestroyEncoder(encoder);

    {
        NVFBC_DESTROY_CAPTURE_SESSION_PARAMS destroyCaptureParams = {};
        destroyCaptureParams.dwVersion = NVFBC_DESTROY_CAPTURE_SESSION_PARAMS_VER;
        g_nvfbc.nvFBCDestroyCaptureSession(fbcHandle, &destroyCaptureParams);
    }
    {
        NVFBC_DESTROY_HANDLE_PARAMS destroyHandleParams = {};
        destroyHandleParams.dwVersion = NVFBC_DESTROY_HANDLE_PARAMS_VER;
        g_nvfbc.nvFBCDestroyHandle(fbcHandle, &destroyHandleParams);
    }

    cuCtxDestroy(cuCtx);
    XCloseDisplay(dpy);

    LOG("Cleanup complete");
    return 0;
}
