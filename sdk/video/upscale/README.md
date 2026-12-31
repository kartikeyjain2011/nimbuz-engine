# VSR NIM AI Upscaling Integration

Integration with **NVIDIA Video Super Resolution NIM** (`nvcr.io/nim/nvidia/vsr-nim:1.0.10`) for AI-powered video upscaling.

## What this is (and isn't)

VSR NIM is a **closed-source, proprietary inference microservice** (a NIM). NVIDIA does not publish its model or inference source, so this is **not** a copy of NVIDIA's code — it cannot be. What NVIDIA publishes is the **gRPC protocol**, which this module implements 1:1:

| Documented item | Value |
|---|---|
| Package | `nvidia.video_processing.v1beta1` |
| Service | `VideoSuperResolutionService` |
| Method | `ProcessVideo(stream StreamingVSRRequest) returns (stream StreamingVSRResponse)` |
| gRPC port | `8001` (`NIM_GRPC_API_PORT`) |
| HTTP health port | `8000` (`NIM_HTTP_API_PORT`) |

Source: [VSR NIM docs](https://docs.nvidia.com/nim/maxine/vsr/1.0.10/). Content rephrased for compliance.

## Files

| File | Purpose |
|---|---|
| `protos/nvidia/video_processing/v1beta1/common.proto` | Enums (`StreamType`, `VideoCodec`, `VideoQuality`) + `Resolution` |
| `protos/nvidia/video_processing/v1beta1/vsr.proto` | Service, `ProcessVideo`, request/response messages |
| `VsrUpscaleTypes.h` | SDK-native config/enums mapped 1:1 to the proto enums |
| `VsrNimClient.h/.cpp` | Bidirectional-streaming gRPC client (PIMPL, build-gated) |

## ⚠️ Proto authoritativeness

The `.proto` files here are **reconstructed from NVIDIA's public API docs**. Package, service, method, enum value names, and request JSON field names are verbatim; **field numbers are self-consistent but not guaranteed wire-compatible** with the released container.

For production, replace them with the authoritative proto from the quickstart bundle:

```bash
ngc registry resource download-version \
  nim/nvidia/vsr-nim-compressed-video-quickstart:1.0.10 --dest vsr-quickstart
# → quickstart/samples/protos/video_processing/{vsr,common}.proto
```

## Build

The gRPC implementation is gated behind `NSDK_ENABLE_VSR_NIM`. **Without it, the SDK builds with zero new dependencies** (the client links as a logging no-op).

To enable:

```bash
# 1. Generate stubs
protoc -I sdk/video/upscale/protos \
  --cpp_out=<gen> --grpc_out=<gen> \
  --plugin=protoc-gen-grpc=$(which grpc_cpp_plugin) \
  nvidia/video_processing/v1beta1/common.proto \
  nvidia/video_processing/v1beta1/vsr.proto

# 2. Configure with the flag + gRPC/protobuf on the include/link path
cmake -DNSDK_ENABLE_VSR_NIM=ON ...
```

## Deploy the VSR NIM sidecar

```bash
docker run -d --name vsr-nim --gpus all \
  -e VSR_MAX_STREAMS=16 -e VSR_GRPC_WORKERS=8 \
  -p 8000:8000 -p 8001:8001 \
  nvcr.io/nim/nvidia/vsr-nim:1.0.10
```

Runs alongside the GPU worker VM (same host / same pod). The worker's `VsrNimClient` connects to `127.0.0.1:8001`.

## Usage

```cpp
#include "video/upscale/VsrNimClient.h"
using namespace nsdk::video::upscale;

VsrUpscaleConfig cfg;
cfg.endpoint     = "127.0.0.1:8001";
cfg.codec        = VsrCodec::H264;
cfg.targetWidth  = 3840;   // upscale to 4K
cfg.targetHeight = 2160;
cfg.quality      = VsrQuality::LOW_LATENCY;  // interactive path

VsrNimClient client;
client.SetOnUpscaledFrame([](const uint8_t* d, size_t n, uint64_t pts, bool eos) {
    // forward upscaled compressed frame to the WebRTC egress encoder/muxer
});
client.SetOnStatus([](int code, const std::string& msg) { /* readiness/errors */ });

if (client.Start(cfg)) {
    // feed compressed frames (Annex-B) from the low-res encode
    client.SubmitFrame(frameData, frameSize, pts);
    // ...
    client.Finish();   // flush
}
```

## ⚠️ Latency: where VSR fits in cloud gaming

VSR NIM does **decode → upscale → re-encode**, adding a transcode hop. It is **not** on the twitch-latency capture→encode path. Appropriate uses:

- **Enhanced-quality mode for non-competitive titles**: render/encode at 1080p on a cheaper GPU tier, upscale to 4K via VSR before final egress. Trades a few ms + GPU for 4K perceived quality at lower render cost.
- **Replay / VOD / clip enhancement** (offline, latency-insensitive).
- **Thin-client upgrade** where the client device can't upscale locally.

Use `VsrQuality::LOW_LATENCY` for interactive paths. For competitive/twitch gameplay, prefer in-engine DLSS or client-side upscaling over a server transcode hop.

## Resolution limits (from docs)

- Input: width 192–4096, height 128–4096
- Max scale ratio: 4× per dimension
- H.264 output: ≤ 4096×4096
- HEVC/AV1 output: ≤ 8192×8192
- Best results: input resolution **lower** than target (e.g. 720p → 1440p/4K)
