// When the encoder overruns its bitrate target, frames are skipped so that the
// stream stays near the target; otherwise no frame is ever skipped.
#include "../sdk/video/FrameBudget.h"

#include <iostream>

using nsdk::video::FrameBudget;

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

    struct Run
    {
        int sent = 0;
        int skipped = 0;
        double mbps = 0.0;
    };

    // `seconds` of capture at `fps`, every encoded frame costing `frameBytes`.
    Run Play(FrameBudget& budget, int64_t targetBps, int fps, size_t frameBytes, int seconds, int64_t startUs = 1)
    {
        Run run;
        for (int i = 0; i < fps * seconds; ++i)
        {
            if (budget.ShouldSkip(targetBps, startUs + int64_t{1000000} * i / fps))
            {
                ++run.skipped;
                continue;
            }
            ++run.sent;
            budget.OnEncoded(frameBytes);
        }
        run.mbps = run.sent * static_cast<double>(frameBytes) * 8.0 / seconds / 1e6;
        return run;
    }
}

int main()
{
    {
        FrameBudget budget;
        const Run run = Play(budget, 20000000, 60, 20000000 / 60 / 8, 10);
        Expect(run.skipped == 0, "an encoder on its target loses no frame");
    }
    {
        FrameBudget budget;
        const Run run = Play(budget, 20000000, 60, 20000000 / 60 / 8 * 104 / 100, 60);
        Expect(run.skipped == 0, "a few percent over the target is normal CBR and loses no frame");
    }
    {
        FrameBudget budget;
        Play(budget, 20000000, 60, 500, 1);
        budget.OnEncoded(20000000 / 60 / 8 * 5);   // key frame worth five frames
        const Run run = Play(budget, 20000000, 60, 20000000 / 60 / 8, 5, 1000001);
        Expect(run.skipped == 0, "one large key frame loses no frame");
    }
    {
        // The measured failure: 59 KB frames at 240 fps, 114 Mbps in total.
        FrameBudget budget;
        const Run run = Play(budget, 20000000, 240, 59000, 10);
        Expect(run.mbps < 20000000 * 1.10 / 1e6, "an overrunning encoder is held near its target");
        Expect(run.sent > 350, "the stream keeps moving while it is held back");
    }
    {
        FrameBudget budget;
        Play(budget, 1500000, 240, 59000, 5);
        const Run run = Play(budget, 1500000, 240, 1500000 / 240 / 8, 5, 5000001);
        Expect(run.skipped < 240, "frames flow again within a second of the scene getting simpler");
    }
    {
        FrameBudget budget;
        budget.OnEncoded(10000000);
        Expect(budget.ShouldSkip(1500000, 1), "a large debt skips");
        budget.Reset();
        Expect(!budget.ShouldSkip(1500000, 2), "a rebuilt encoder starts without debt");
        budget.OnEncoded(10000000);
        Expect(!budget.ShouldSkip(0, 3), "no target means no limit");
    }

    if (g_failures == 0)
        std::cout << "frame_budget_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
