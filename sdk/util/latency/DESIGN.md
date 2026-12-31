# NimbusStream Latency Budget Controller — Design Document

## Patent Analysis: NVIDIA US10616086B2

### What the patent claims (verbatim from Claim 1):
> "dynamically adjusting the rendering frame rate based on the monitored network
> latency, wherein the rendering frame rate is dynamically increased when the
> monitored network latency increases and is dynamically decreased when the
> monitored network latency decreases"

### What this means technically:
- **Input signal**: Network latency (single variable)
- **Control variable**: Rendering frame rate (single output)
- **Direction**: Inverse relationship — bad network → faster render, good network → slower render
- **Mechanism**: Threshold comparison (Claim 3: "comparing the network latency with a first pre-determined latency")
- **Purpose**: "The extra 16 to 17 milliseconds per frame can be used to compensate for delays in the network infrastructure" (col. 3, lines 50-55)

### Additional claims:
- Claim 39: Buffer at server stores encoded video
- Claim 40: Streaming rate from buffer is separate from render rate
- Claim 41: Streaming rate is ALSO dynamically adjusted

---

## Our Approach: Latency Budget Allocation (5 Techniques)

### Why it's legally distinct:

| Aspect | NVIDIA Patent | NimbusStream |
|--------|--------------|--------------|
| Input signal | Network latency only | 5 pipeline stages measured independently |
| Control variable | Game render FPS | Capture interval (we don't control game render) |
| Direction | Inverse (bad network → faster render) | Budget remainder (any stage overrun → compress others) |
| Mechanism | Threshold comparison | Continuous proportional + PID control |
| Scope | Server render rate | Capture rate + VBV buffer + slice dispatch + client buffer |
| Prediction | None (reactive) | EWMA jitter prediction with spike detection |

### Critical distinction:
We capture an EXTERNAL application (game running independently). We cannot control its render rate.
We control the CAPTURE INTERVAL — how often we grab frames from NvFBC.
This is fundamentally different from NVIDIA's patent which controls the game's render rate.

---

## Technique 1: Adaptive Capture Rate Governor

**Patent avoidance**: We don't "increase frame rate when latency increases."
We compute capture interval from budget remainder across ALL stages.

**Algorithm**:
```
measuredTotal = capture + encode + network/2 + decode + display
remainder = totalBudget - measuredTotal - reserve
adjustment = -remainder * 0.3  (proportional, continuous)
captureInterval = baseInterval + adjustment + pidCorrection
```

**Integration point**: `AVStreamer::VideoCaptureThreadFunc()` — replace fixed sleep with
`LatencyBudgetController::RunControlCycle().targetCaptureIntervalUs`

---

## Technique 2: Zero-Copy Capture-to-Encode Registration

**What it does**: Eliminates the `cuMemcpy2D` in `VideoEncodeEngine::SubmitFrame()` by
registering NvFBC's output CUdeviceptr directly with NVENC at session start.

**Current flow** (with copy):
```
NvFBC GrabFrame → CUdeviceptr (NvFBC-owned)
  → cuMemcpy2D into pre-allocated NVENC input buffer
    → NvEncMapInputResource → NvEncEncodePicture
```

**Zero-copy flow** (direct registration):
```
NvFBC GrabFrame → CUdeviceptr (NvFBC-owned)
  → NvEncRegisterResource(CUdeviceptr) [done once at session start per NvFBC texture]
    → NvEncMapInputResource → NvEncEncodePicture → NvEncUnmapInputResource
```

**Savings**: ~0.5-1ms per frame (eliminates D2D memcpy for 1920x1080 NV12 = 3MB)

**Integration point**: `NvFBCCapture::InitOnCaptureThread()` — after NvFBC setup,
register the capture buffer(s) with NVENC. `AVStreamer::CaptureVideo()` — skip the
cuMemcpy and pass NvFBC's ptr directly to `MonoscopicVideoOutput::SubmitCapturedFrame()`.

**Caveat**: NvFBC may reuse/rotate buffers. Need to register ALL buffers NvFBC provides
(typically 2 for double-buffering) and select the correct registered resource per-frame
based on `dwTextureIndex` from `NVFBC_FRAME_GRAB_INFO`.

---

## Technique 3: Client Decode Buffer Feedback Loop (PID Controller)

**Patent avoidance**: NVIDIA US11700402 monitors "frame buffer fill level" and uses
threshold-based adjustment. We use a PID controller targeting exactly 1 frame.

**Client protocol** (DataChannel JSON, sent every frame):
```json
{
  "type": "bufferFeedback",
  "decodeQueueDepth": 1,
  "decodeTimeUs": 3200,
  "displayTimeUs": 5800,
  "clientTimestampUs": 1234567890,
  "lastFramePts": 90000,
  "displayRefreshHz": 60.0
}
```

**PID controller**:
- Setpoint: 1.0 frames buffered
- Error: 1.0 - actualBufferDepth
- Output: rate adjustment factor (-0.4 to +0.25)
- Applied to capture interval as additive correction

**Why PID is different from threshold**:
- Threshold: if buffer > 2, slow down. if buffer < 1, speed up. (discrete)
- PID: continuously adjusts proportionally to error magnitude + integral + derivative

**Integration point**: `WebRTCServerSessionImpl::OnDataChannelMessage()` → parse
bufferFeedback → `LatencyBudgetController::OnClientFeedback()`

---

## Technique 4: Progressive Encode Dispatch

**What it does**: When enabled, NVENC encodes in 4 horizontal slices. Each slice's
bitstream is dispatched to WebRTC immediately after encoding, before the full frame
is complete.

**NVENC configuration**:
```cpp
encodeConfig.encodeCodecConfig.h264Config.sliceMode = 3;       // Slice per MB row
encodeConfig.encodeCodecConfig.h264Config.sliceModeData = 4;   // 4 slices
```

**Dispatch flow**:
```
Slice 0 encoded → RTP packets sent immediately
Slice 1 encoded → RTP packets sent immediately
Slice 2 encoded → RTP packets sent immediately
Slice 3 encoded → RTP packets sent immediately (+ RTCP SR)
```

**Savings**: Client can begin decoding slice 0 while slices 1-3 are still encoding.
At 1080p with 4 slices, each slice is 270 lines. If encode takes 4ms total,
first slice is available at ~1ms — saving 3ms of decode start latency.

**When enabled**: Only when jitter is high or frames are large (>100KB).
Normal conditions: single-slice (better compression efficiency).

**Integration point**: `VideoEncodeEngine::Init()` — configure slice mode based on
`ControlOutput.sliceCount`. `MonoscopicVideoOutput::RetrieveAndSendEncodedFrame()` —
if slice dispatch enabled, call `NvEncLockBitstream` per-slice and send each immediately.

---

## Technique 5: Network Jitter Predictor

**What it does**: Predicts upcoming jitter using RFC 6298-style EWMA + variance tracking.
Pre-emptively adjusts VBV buffer size before congestion manifests as packet loss.

**Algorithm** (per RTT sample):
```
jitterSample = |currentRtt - previousRtt|
ewmaJitter = (1 - α) * ewmaJitter + α * jitterSample       [α = 0.125]
deviation = |jitterSample - ewmaJitter|
ewmaVariance = (1 - β) * ewmaVariance + β * deviation       [β = 0.25]
spikeThreshold = ewmaJitter + 4 * ewmaVariance
spikeDetected = (jitterSample > spikeThreshold)
```

**VBV adjustment**:
```
adaptiveVBV = baseFrameDuration + ewmaJitter + 2 * ewmaVariance
```

Higher VBV during jitter → encoder produces more consistent frame sizes →
fewer large frames that would cause queuing delay on congested links.

**Integration point**: `ABREngine::OnWebRTCStats()` feeds RTT to
`LatencyBudgetController::OnRttMeasurement()`. VBV output applied via
`NvEncReconfigureEncoder` (same path as existing ABR bitrate changes).

---

## Integration Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                    AVStreamer (capture loop)                   │
│                                                               │
│  ┌──────────┐    ┌──────────────────┐    ┌───────────────┐  │
│  │ NvFBC    │───▶│ LatencyBudget    │───▶│ VideoEncode   │  │
│  │ Capture  │    │ Controller       │    │ Engine        │  │
│  └──────────┘    │                  │    └───────────────┘  │
│       │          │ • Budget calc    │           │            │
│       │          │ • PID control    │           │            │
│       │          │ • Jitter predict │           ▼            │
│       │          │ • Slice decision │    ┌───────────────┐  │
│       │          └──────────────────┘    │ WebRTC        │  │
│       │                   ▲              │ Transport     │  │
│       │                   │              └───────────────┘  │
│       │                   │                     │            │
│       │          ┌────────┴────────┐            │            │
│       │          │ Client Feedback │◀───────────┘            │
│       │          │ (DataChannel)   │                         │
│       │          └─────────────────┘                         │
│       │                                                       │
│       ▼                                                       │
│  captureInterval = RunControlCycle().targetCaptureIntervalUs │
└─────────────────────────────────────────────────────────────┘
```

## Files Created

- `sdk/util/latency/LatencyBudgetController.h` — Header with all types and interface
- `sdk/util/latency/LatencyBudgetController.cpp` — Full implementation
- `sdk/util/latency/DESIGN.md` — This document

## Next Steps (Integration)

1. Add `#include "sdk/util/latency/LatencyBudgetController.h"` to `ServerAppLinux.cpp`
2. Initialize in `InitStreamer()` after ABREngine
3. Wire `OnCaptureComplete()` in `AVStreamer::CaptureVideo()`
4. Wire `OnEncodeComplete()` in `MonoscopicVideoOutput::RetrieveAndSendEncodedFrame()`
5. Wire `OnRttMeasurement()` from WebRTC DataChannel ping/pong
6. Wire `OnClientFeedback()` from DataChannel JSON messages
7. Use `RunControlCycle().targetCaptureIntervalUs` as sleep duration in capture thread
8. Add client-side bufferFeedback reporting to web-app WebRTC client
