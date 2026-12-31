// Which display mode a requested picture size lands on.
#include "../sdk/video/StreamModePolicy.h"

#include <iostream>

using namespace nsdk::video;

namespace
{
    int g_failures = 0;

    void Expect(bool condition, const char* what)
    {
        if (!condition)
        {
            ++g_failures;
            std::cerr << "FAIL: " << what << "\n";
        }
    }

    const std::vector<DisplayMode> kModes = {
        { 1280, 720, 240 }, { 1280, 800, 120 }, { 1920, 1080, 240 }, { 1920, 1200, 240 }, { 2340, 1080, 120 },
        { 2560, 1440, 240 }, { 2560, 1600, 240 }, { 3440, 1440, 240 }, { 3120, 1440, 120 }, { 3840, 2160, 240 }, { 5120, 1440, 240 },
    };
    constexpr ModeLimits k4kH264 = { 3840, 2160, kH264MaxSide };
    constexpr ModeLimits k4kHevc = { 3840, 2160, kHevcMaxSide };
    constexpr ModeLimits k1080p = { 1920, 1080, kH264MaxSide };

    void ExpectPick(uint32_t w, uint32_t h, const ModeLimits& limits, uint32_t pw, uint32_t ph, const char* what)
    {
        const auto mode = PickDisplayMode(kModes, w, h, limits);
        Expect(mode && mode->width == pw && mode->height == ph, what);
    }
}

int main()
{
    ExpectPick(3440, 1440, k4kH264, 3440, 1440, "an offered size is used exactly");
    ExpectPick(2796, 1290, k4kH264, 3120, 1440, "a phone keeps its shape");
    ExpectPick(3024, 1890, k4kH264, 2560, 1600, "a 16:10 laptop gets 16:10");
    ExpectPick(7680, 4320, k4kH264, 3840, 2160, "a size above everything gets the largest of its shape");
    ExpectPick(100, 60, k4kH264, 1280, 720, "a tiny size gets the smallest of its shape");

    ExpectPick(5120, 1440, k4kHevc, 5120, 1440, "HEVC reaches past 4096 pixels");
    ExpectPick(5120, 1440, k4kH264, 3440, 1440, "H.264 stops at 4096 pixels per side");

    ExpectPick(3840, 2160, k1080p, 1920, 1080, "the plan ceiling lowers the size, not the shape");
    ExpectPick(1920, 1200, k1080p, 1920, 1200, "16:10 counts as the plan's size");
    Expect(!FitsLimits(2560, 1080, k1080p), "ultrawide has more pixels than the 1080p plan");

    Expect(!PickDisplayMode({}, 1920, 1080, k4kH264), "no modes, no pick");
    Expect(!PickDisplayMode(kModes, 0, 1080, k4kH264), "zero is not a size");
    Expect(!FitsLimits(1921, 1080, k4kH264), "odd sizes cannot be encoded");
    Expect(UsableModes(kModes, k1080p).size() == 4, "the player is only offered what the plan allows");

    using Rates = std::vector<uint32_t>;
    const Rates full = { 60, 90, 120, 144, 160, 165, 190, 240 };
    for (const uint32_t fps : { 60u, 90u, 120u, 144u, 160u, 165u, 190u, 240u })
        Expect(PickRefresh(full, fps) == fps, "every offered frame rate gets a display at exactly that rate");
    Expect(PickRefresh(full, 30) == 60, "30 fps shows each frame twice at 60 Hz");
    Expect(PickRefresh({ 60, 120, 240 }, 80) == 240, "an even multiple beats the next higher rate");
    Expect(PickRefresh({ 60, 165 }, 160) == 165 && PickRefresh({ 60, 120 }, 240) == 120, "otherwise the next higher, or the highest");
    Expect(PickRefresh({ 59, 119 }, 60) == 59 && PickRefresh({ 59, 119 }, 120) == 119, "Windows rounds 59.94 down");
    Expect(PickRefresh({}, 60) == 0, "no rates");
    Expect(EvenFrameRates(full) == Rates({ 30, 60, 90, 120, 144, 160, 165, 190, 240 }), "a full size offers all of them");
    Expect(EvenFrameRates({ 60, 120, 240 }) == Rates({ 30, 60, 120, 240 }), "a size with fewer rates offers fewer");
    Expect(EvenFrameRates({ 60 }) == Rates({ 30, 60 }), "a 60 Hz size");

    Expect(SmoothFps(1920, 1080, 240) == 240 && SmoothFps(2560, 1440, 240) == 240, "1080p and 1440p start at the plan's rate");
    Expect(SmoothFps(3840, 2160, 240) == 90 && SmoothFps(3840, 2160, 60) == 60, "4K starts at a rate the encoder holds");
    Expect(SmoothFps(1280, 720, 75) == 75 && SmoothFps(7680, 4320, 30) == 30 && SmoothFps(7680, 4320, 240) == 60, "never above what was asked for");

    Expect(LadderCodeFor(600) == 0 && LadderCodeFor(1080) == 1 && LadderCodeFor(1200) == 1 &&
           LadderCodeFor(1440) == 2 && LadderCodeFor(2160) == 3, "older clients see the nearest rung");

    if (g_failures == 0)
        std::cout << "stream_mode_policy_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
