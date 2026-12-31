// The most an automatic stream spends on a picture of this size and rate.
//
// More than this can't be seen in a game picture, and it is what fills a
// player's line: with 150 Mbps allowed at 1080p60, two streams put 88 Mbps on a
// line of 38 (30 December 2026). The steps are the connection speeds NVIDIA asks
// for GeForce NOW: 15 Mbps for 720p60, 25 for 1080p60, 35 for 1440p120, 45 for
// 4K120 and 55 for 240 FPS and more at up to 1440p. 1080p above 60 FPS and 4K
// above 120 are our own steps between those.
//
// A player who picks a bitrate by hand isn't bound by this.
//
// The website has the same table (lib/stream/video.ts, pictureCeiling).
// Header-only. MIT License - Copyright (c) 2025 NimbusPlay
#pragma once

#include <cstdint>

namespace nsdk::video
{
    constexpr int64_t PictureCeilingBps(uint32_t width, uint32_t height, float fps)
    {
        const int64_t pixels = static_cast<int64_t>(width) * height;
        if (pixels <= 0) return 0;                                       // not known: no ceiling
        const bool qhd = pixels <= 3840LL * 1600;                        // up to ultrawide 1440p
        if (fps > 121.0f) return qhd ? 55'000'000 : 65'000'000;
        if (pixels <= 1280LL * 800) return fps > 61.0f ? 25'000'000 : 15'000'000;
        if (pixels <= 1920LL * 1200) return fps > 61.0f ? 35'000'000 : 25'000'000;
        return qhd ? 35'000'000 : 45'000'000;
    }
}
