/*
 * NimbusStream SDK — Timestamp Calibrator (Stub)
 *
 * AMD ref: sdk/util/pipeline/TimestampCalibrator.h
 * AMD equivalent: ssdk::util::TimestampCalibrator
 * Namespace: nsdk::util
 *
 * Synchronizes low-latency video timestamps to audio clock.
 * AMD's implementation adjusts video PTS to maintain A/V sync
 * when video and audio capture have independent clocks.
 *
 * Currently a stub — will be implemented when audio capture
 * (PulseAudio/PipeWire) is added.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::util
{
    class TimestampCalibrator
    {
    public:
        /// AMD 1:1: Called from CaptureVideo() before SubmitInput().
        /// Adjusts video frame timestamp for A/V sync.
        /// Stub: no-op until audio capture is implemented.
        void SubmitVideo(int64_t& /*pts*/) {}

        /// AMD 1:1: Called from CaptureAudio() before AudioOutput::SubmitInput().
        /// Records audio timestamp for calibration reference.
        /// Stub: no-op until audio capture is implemented.
        void SubmitAudio(int64_t /*pts*/) {}

        /// Reset calibration state (e.g., on session boundary).
        void Reset() {}
    };

} // namespace nsdk::util
