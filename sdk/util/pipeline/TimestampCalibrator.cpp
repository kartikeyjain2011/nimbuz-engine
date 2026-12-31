/*
 * NimbusStream SDK — Timestamp Calibrator (Implementation)
 *
 * AMD ref: ssdk::util::TimestampCalibrator
 *   - AMD uses amf::AMFData* (AMF pipeline surfaces) for SubmitVideo/SubmitAudio
 *   - AMD adjusts video PTS relative to audio clock for A/V sync
 *
 * Our implementation:
 *   - All methods are inline stubs in TimestampCalibrator.h
 *   - Takes int64_t timestamps directly (no AMF dependency)
 *   - Will be implemented when audio capture (PulseAudio/PipeWire) is added
 *   - Per amd-sdk-1to1-audit.md BUG 2: stub until audio pipeline exists
 *
 * This .cpp exists only to satisfy the GLOB_RECURSE build system.
 *
 * Namespace: nsdk::util
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TimestampCalibrator.h"
