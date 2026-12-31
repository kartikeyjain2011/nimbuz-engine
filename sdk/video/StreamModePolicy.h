// Which display mode a requested picture size lands on. Pure and header-only so
// it can be tested without a display.
//
// The virtual display only runs modes from its list, so a size that is not in it
// gets the closest shape and size that is, within the session's limits.
// MIT License - Copyright (c) 2025 NimbusPlay
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace nsdk::video
{
    struct DisplayMode
    {
        uint32_t width  = 0;
        uint32_t height = 0;
        uint32_t maxHz  = 0;   // highest refresh offered at this size
        std::vector<uint32_t> rates = {};   // every refresh offered, lowest first
    };

    struct ModeLimits
    {
        uint32_t ceilingWidth  = 0;   // plan ceiling, compared by pixel count
        uint32_t ceilingHeight = 0;
        uint32_t encoderMax    = 0;   // NVENC's per-side limit for the codec
    };

    // NVENC per-side limits: H.264 4096, HEVC and AV1 8192.
    constexpr uint32_t kH264MaxSide = 4096;
    constexpr uint32_t kHevcMaxSide = 8192;

    // Rungs of the older code-based exchange (transport_common::ResolutionCode).
    struct LadderRung { uint32_t width; uint32_t height; };
    constexpr LadderRung kResolutionLadder[] = {
        { 1280, 720 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 },
    };
    constexpr size_t kResolutionLadderSize = sizeof(kResolutionLadder) / sizeof(kResolutionLadder[0]);

    // The ceiling is a pixel budget with 1/8 headroom, so the 16:10 version of a
    // plan's size (1920x1200 for 1080p) counts as that size.
    inline bool FitsLimits(uint32_t width, uint32_t height, const ModeLimits& limits)
    {
        if (width == 0 || height == 0 || (width % 2) != 0 || (height % 2) != 0) return false;
        if (width > limits.encoderMax || height > limits.encoderMax) return false;
        const uint64_t pixels  = static_cast<uint64_t>(width) * height;
        const uint64_t ceiling = static_cast<uint64_t>(limits.ceilingWidth) * limits.ceilingHeight;
        return pixels * 8 <= ceiling * 9;
    }

    inline std::vector<DisplayMode> UsableModes(const std::vector<DisplayMode>& offered, const ModeLimits& limits)
    {
        std::vector<DisplayMode> usable;
        for (const DisplayMode& mode : offered)
            if (FitsLimits(mode.width, mode.height, limits)) usable.push_back(mode);
        return usable;
    }

    // The exact size when it is usable, otherwise the closest one. Shape weighs
    // four times size: a wrong shape shows as black bars, a wrong size is scaled.
    inline std::optional<DisplayMode> PickDisplayMode(const std::vector<DisplayMode>& offered,
                                                      uint32_t width, uint32_t height, const ModeLimits& limits)
    {
        if (width == 0 || height == 0) return std::nullopt;
        std::optional<DisplayMode> best;
        double bestCost = 0.0;
        for (const DisplayMode& mode : UsableModes(offered, limits))
        {
            if (mode.width == width && mode.height == height) return mode;
            const double shape = std::fabs(std::log((static_cast<double>(mode.width) / mode.height) /
                                                    (static_cast<double>(width) / height)));
            const double size = std::fabs(std::log((static_cast<double>(mode.width) * mode.height) /
                                                   (static_cast<double>(width) * height)));
            const double cost = 4.0 * shape + size;
            if (!best || cost < bestCost)
            {
                best = mode;
                bestCost = cost;
            }
        }
        return best;
    }

    // Windows reports 59.94 Hz as 59 and 119.88 as 119.
    inline bool CarriesEvenly(uint32_t hz, uint32_t fps)
    {
        return fps != 0 && hz != 0 && (hz % fps == 0 || (hz + 1) % fps == 0);
    }

    // The refresh rate for a frame rate: the same one, else the lowest multiple, so
    // every frame stays up equally long (160 fps on a 165 Hz display would stutter).
    // Without an even one: the lowest above it, else the highest there is.
    inline uint32_t PickRefresh(const std::vector<uint32_t>& rates, uint32_t fps)
    {
        for (const uint32_t hz : rates) if (CarriesEvenly(hz, fps)) return hz;
        for (const uint32_t hz : rates) if (hz >= fps) return hz;
        return rates.empty() ? 0 : rates.back();
    }

    // What a player is offered; every one of these is a real rate at some size.
    constexpr uint32_t kFrameRates[] = { 30, 60, 75, 90, 100, 120, 144, 160, 165, 180, 190, 200, 240 };

    // The frame rates a display with these refresh rates shows evenly.
    inline std::vector<uint32_t> EvenFrameRates(const std::vector<uint32_t>& rates)
    {
        std::vector<uint32_t> list;
        for (const uint32_t fps : kFrameRates)
            for (const uint32_t hz : rates)
                if (CarriesEvenly(hz, fps)) { list.push_back(fps); break; }
        return list;
    }

    // Encoder throughput measured on an L40S-16Q with a moving picture: 2560x1440
    // holds 219 of 240 fps (885M pixels/s), 3840x2160 only 61 of 120 (995M).
    constexpr uint64_t kSmoothPixelsPerSecond = 900'000'000;

    // For a start setting that nobody picked: the wanted rate, or the highest usual
    // one the encoder keeps up with at this size. A player may still pick more.
    inline uint32_t SmoothFps(uint32_t width, uint32_t height, uint32_t wanted)
    {
        const uint64_t pixels = static_cast<uint64_t>(width) * height;
        if (pixels * wanted <= kSmoothPixelsPerSecond) return wanted;
        for (const uint32_t rate : { 165u, 144u, 120u, 90u, 60u })
            if (rate < wanted && pixels * rate <= kSmoothPixelsPerSecond) return rate;
        return (std::min)(wanted, 60u);
    }

    // Closest rung for clients that only know the four codes, by picture height.
    inline uint8_t LadderCodeFor(uint32_t height)
    {
        uint8_t code = 0;
        for (uint8_t i = 0; i < kResolutionLadderSize; ++i)
            if (height >= kResolutionLadder[i].height) code = i;
        return code;
    }
}
