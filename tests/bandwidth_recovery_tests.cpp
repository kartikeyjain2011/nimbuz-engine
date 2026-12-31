// A false alarm of the bandwidth estimator is undone, a real drop stands.
#include "../sdk/video/BandwidthRecovery.h"

#include <iostream>

using nsdk::video::BandwidthRecovery;

namespace
{
    int g_failures = 0;

    void Expect(bool condition, const char* what)
    {
        if (condition) return;
        ++g_failures;
        std::cerr << "FAIL: " << what << "\n";
    }

    constexpr int64_t M = 1'000'000;

    void DisplayChange()
    {
        // From the log of 24 December: the switch to 160 fps.
        BandwidthRecovery r;
        r.OnEstimate(24'970'885, 21 * M, 0, 1000);
        r.OnEstimate(31'730'861, 21 * M, 0, 4000);
        r.OnEstimate(3'222'491, 14'410'000, 4300, 4500);
        Expect(r.Restart(0.005, 4600) == 0, "waits until the estimate has settled");
        Expect(r.Restart(0.005, 4850) == static_cast<int64_t>(31'730'861 * 0.85), "back near the earlier rate");
        Expect(r.Restart(0.005, 5000) == 0, "once");
        r.OnEstimate(27 * M, 20 * M, 4300, 5200);
        Expect(r.Restart(0.0, 9000) == 0, "nothing to do while it holds");
    }

    void RealDrop()
    {
        BandwidthRecovery r;
        r.OnEstimate(30 * M, 28 * M, 0, 1000);
        r.OnEstimate(4 * M, 27 * M, 0, 2000);
        Expect(r.Restart(0.0, 2500) == 0, "the stream was filling its rate");

        BandwidthRecovery lossy;
        lossy.OnEstimate(30 * M, 28 * M, 0, 1000);
        lossy.OnEstimate(4 * M, 5 * M, 0, 2000);
        Expect(lossy.Restart(0.05, 2500) == 0, "packets are being lost");
        Expect(lossy.Restart(0.0, 3500) == static_cast<int64_t>(30 * M * 0.85), "until that stops");
    }

    void SecondDropIsBelieved()
    {
        BandwidthRecovery r;
        r.OnEstimate(30 * M, 5 * M, 0, 1000);
        r.OnEstimate(4 * M, 5 * M, 0, 2000);
        Expect(r.Restart(0.0, 2400) > 0, "first try");
        r.OnEstimate(4 * M, 5 * M, 0, 3000);
        Expect(r.Restart(0.0, 3500) == 0 && r.Restart(0.0, 7000) == 0, "the earlier rate did not hold");
        // A later false alarm: not within the doubled waiting time.
        r.OnEstimate(12 * M, 5 * M, 0, 8000);
        r.OnEstimate(3 * M, 1 * M, 0, 9000);
        Expect(r.Restart(0.0, 9500) == 0, "patience grows after a failed try");
        Expect(r.Restart(0.0, 12'600) > 0, "and ends");
    }

    void SlowSlide()
    {
        // 34 to 15 Mbps in steps while a game sent 14 to 22.
        BandwidthRecovery r;
        r.OnEstimate(34 * M, 21 * M, 0, 1000);
        r.OnEstimate(24 * M, 21 * M, 0, 2000);
        Expect(r.Restart(0.0, 2400) == 0, "small steps are the estimator's business");
        r.OnEstimate(15 * M, 14 * M, 0, 3500);
        Expect(r.Restart(0.0, 3900) == static_cast<int64_t>(34 * M * 0.85), "together they are a large drop");
    }

    void TooLate()
    {
        BandwidthRecovery r;
        r.OnEstimate(30 * M, 5 * M, 0, 1000);
        r.OnEstimate(4 * M, 3 * M, 0, 2000);
        Expect(r.Restart(0.1, 6900) == 0 && r.Restart(0.0, 7100) == 0, "old news is dropped");
        Expect(BandwidthRecovery().Restart(0.0, 1) == 0, "nothing known yet");
    }
}

int main()
{
    DisplayChange();
    RealDrop();
    SecondDropIsBelieved();
    SlowSlide();
    TooLate();
    if (g_failures == 0) std::cout << "bandwidth_recovery_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
