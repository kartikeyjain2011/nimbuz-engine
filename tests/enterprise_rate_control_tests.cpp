// The encoder follows a measured path, and ignores a delay crater while the
// pipe is full and packets are arriving.
#include "../sdk/video/EnterpriseRateControl.h"

#include <iostream>

using nsdk::video::EnterpriseRateControl;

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

    EnterpriseRateControl::Sample Base()
    {
        EnterpriseRateControl::Sample s;
        s.floorBps = 1500000;
        s.ceilingBps = 50 * M;
        s.encoderBps = 8 * M;
        s.gccBps = 8 * M;
        s.smoothedBps = 8 * M;
        return s;
    }
}

int main()
{
    EnterpriseRateControl ctl;

    {
        auto s = Base();
        s.ceilingBps = 150 * M;
        s.encoderBps = 107002922;
        s.sentBps = 46898634;
        s.gccBps = s.smoothedBps = 90417235;
        s.streamFps = 60;
        s.clientFps = 0;
        s.haveLoss = true;
        s.loss = 0.40;
        const auto d = ctl.Decide(s);
        Expect(!d.hold && d.urgent && d.reason == EnterpriseRateControl::Reason::LossDecrease &&
                   d.candidateBps == s.sentBps * 8 / 10,
               "a frozen receiver overrides the application-limited hold");
        s.encoderBps = d.candidateBps;
        s.freshLoss = false;
        Expect(ctl.Decide(s).hold, "a stale loss report cannot compound the decrease");
        s.gccBps = 8 * M;
        Expect(ctl.Decide(s).candidateBps == 8 * M, "a lower network estimate still wins");
    }

    {
        auto s = Base();
        s.gccBps = s.smoothedBps = 3 * M;
        const auto d = ctl.Decide(s);
        Expect(!d.hold && d.urgent && d.candidateBps == 3 * M,
               "no send-rate sample follows a collapse at once");
    }

    {
        auto s = Base();
        s.encoderBps = 32 * M;
        s.sentBps = 14 * M;
        s.gccBps = s.smoothedBps = 3222491;
        s.haveLoss = true;
        s.loss = 0.005;
        s.pausedRecently = true;
        const auto d = ctl.Decide(s);
        Expect(d.hold && d.reason == EnterpriseRateControl::Reason::ApplicationLimited,
               "a pause does not give the crater to the encoder");
    }

    {
        ctl.Reset();
        auto s = Base();
        s.encoderBps = 20 * M;
        s.sentBps = 18 * M;
        s.gccBps = s.smoothedBps = 3 * M;
        s.haveLoss = true;
        s.loss = 0.004;
        const auto d = ctl.Decide(s);
        Expect(d.urgent && d.reason == EnterpriseRateControl::Reason::DelayStep &&
                   d.candidateBps == 17 * M,
               "a full pipe with clean loss takes one 0.85 step");
    }

    {
        ctl.Reset();
        auto s = Base();
        s.encoderBps = 20 * M;
        s.sentBps = 18 * M;
        s.gccBps = s.smoothedBps = 20 * M;
        s.haveLoss = true;
        s.loss = 0.20;
        const auto d = ctl.Decide(s);
        Expect(d.reason == EnterpriseRateControl::Reason::LossDecrease &&
                   d.candidateBps == 18 * M,
               "loss above 10% uses the GCC loss factor");
    }

    {
        ctl.Reset();
        auto s = Base();
        s.encoderBps = 8 * M;
        s.sentBps = 1 * M;
        s.gccBps = s.smoothedBps = 40 * M;
        const auto d = ctl.Decide(s);
        Expect(d.hold && d.reason == EnterpriseRateControl::Reason::AppLimitedUpCap,
               "a still picture cannot walk the target to the estimate");
    }

    {
        ctl.Reset();
        auto s = Base();
        s.encoderBps = 20 * M;
        s.sentBps = 18 * M;
        s.gccBps = s.smoothedBps = 20 * M;
        s.haveLoss = true;
        s.loss = 0.04;
        s.streamFps = 160;
        s.clientFps = 40;
        const auto d = ctl.Decide(s);
        Expect(d.reason == EnterpriseRateControl::Reason::ClientQuality &&
                   d.candidateBps == 17 * M,
               "a client well under the stream rate, with loss, cuts bitrate");
    }

    {
        ctl.Reset();
        auto warm = Base();
        warm.encoderBps = 20 * M;
        warm.sentBps = 18 * M;
        warm.gccBps = warm.smoothedBps = 20 * M;
        warm.haveLoss = true;
        warm.loss = 0.03;
        for (int i = 0; i < 30; ++i) ctl.Decide(warm);
        auto s = warm;
        s.loss = 0.055;
        s.gccBps = s.smoothedBps = 28 * M;
        const auto d = ctl.Decide(s);
        Expect(d.hold && d.reason == EnterpriseRateControl::Reason::LossHold,
               "loss that matches the link's background does not raise or cut");
        s.loss = 0.16;
        const auto cut = ctl.Decide(s);
        Expect(cut.reason == EnterpriseRateControl::Reason::LossDecrease && cut.candidateBps < 20 * M,
               "a jump above background loss still cuts");
    }

    {
        ctl.Reset();
        auto s = Base();
        s.encoderBps = 4250000;
        s.sentBps = 35000;
        s.gccBps = s.smoothedBps = 1500000;
        s.haveLoss = true;
        s.loss = 0.0;
        s.clientFps = 60;
        s.streamFps = 60;
        s.qualityBps = 15 * M;
        const auto d = ctl.Decide(s);
        Expect(!d.hold && !d.urgent && d.reason == EnterpriseRateControl::Reason::QualityRestore &&
                   d.candidateBps == 15 * M,
               "a clean link stuck under the picture rate is restored");
    }

    {
        ctl.Reset();
        auto s = Base();
        s.encoderBps = 20 * M;
        s.sentBps = 18 * M;
        s.gccBps = s.smoothedBps = 3 * M;
        s.haveLoss = true;
        s.loss = 0.004;
        s.qualityBps = 30 * M;
        const auto d = ctl.Decide(s);
        Expect(d.reason == EnterpriseRateControl::Reason::DelayStep && d.candidateBps == 17 * M,
               "a full pipe does not restore quality while the estimate is falling");
    }

    if (g_failures == 0) std::cout << "enterprise_rate_control_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
