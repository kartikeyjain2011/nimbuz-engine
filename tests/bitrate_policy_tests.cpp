// Who sets the encoder bitrate at the edges of a WebRTC session: rtpgccbwe's
// starting estimate when it begins, and nobody when a viewer leaves.
#include "../sdk/util/QoS/QoS.h"
#include "../sdk/video/ABREngine.h"
#include "../sdk/video/PictureBitrate.h"

#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

using nsdk::util::QoS;
using nsdk::video::ABREngine;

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

    constexpr int64_t kFloor = 1500000;
    constexpr int64_t kCeiling = 50000000;
    constexpr int64_t kStart = 8000000;

    // The live transport's configuration (WebRTCServerTransportImpl::Start).
    void InitLikeWebRTC(ABREngine& abr, std::vector<uint32_t>& applied)
    {
        ABREngine::InitParams params;
        params.minBitrateBps = kFloor;
        params.maxBitrateBps = kCeiling;
        params.strategy = ABREngine::Strategy::ADJUST_VIDEOBITRATE;
        params.statsBasedABREnabled = false;
        params.enableResolutionScaling = false;
        params.useGCCBandwidth = false;
        abr.Init(params);
        abr.SetReconfigureCallback(
            [&applied](const ABREngine::ReconfigureRequest& req) { applied.push_back(req.bitrateBps); });
    }

    struct QoSCalls : QoS::QoSCallback
    {
        int fps = 0;
        std::vector<int64_t> bitrates;
        void OnQoSFpsChange(nsdk::transport_common::StreamID, float) override { ++fps; }
        void OnQoSBitrateChange(nsdk::transport_common::StreamID, int64_t bps) override { bitrates.push_back(bps); }
        void OnQoSPanic(nsdk::transport_common::StreamID, QoS::QoSPanic) override {}
        void OnQoSPanicEnded(nsdk::transport_common::StreamID) override {}
    };

    QoSCalls LastViewerLeaves(bool controlsBitrate)
    {
        QoSCalls calls;
        QoS qos(&calls, nsdk::transport_common::DEFAULT_STREAM);
        QoS::InitParams params;
        params.strategy = QoS::QoSStrategy::ADJUST_VIDEOBITRATE;
        params.maxBitrate = kCeiling;
        params.controlsBitrate = controlsBitrate;
        qos.Init(params);
        qos.UpdateSessionStats(1, 0, 0.0f, 0, 0.0f, 0);
        qos.UnregisterSession(1);
        return calls;
    }
}

int main()
{
    using nsdk::video::PictureCeilingBps;
    static_assert(PictureCeilingBps(1280, 720, 60) == 15000000);
    static_assert(PictureCeilingBps(1920, 1080, 60) == 25000000);
    static_assert(PictureCeilingBps(1920, 1200, 120) == 35000000);
    static_assert(PictureCeilingBps(2560, 1440, 120) == 35000000);
    static_assert(PictureCeilingBps(3440, 1440, 60) == 35000000);
    static_assert(PictureCeilingBps(3840, 2160, 120) == 45000000);
    static_assert(PictureCeilingBps(1920, 1080, 240) == 55000000);
    static_assert(PictureCeilingBps(0, 0, 60) == 0);
    {
        ABREngine abr;
        std::vector<uint32_t> applied;
        InitLikeWebRTC(abr, applied);
        abr.StartWebRTCEstimate(40000000);
        abr.SetPictureCeiling(25000000);
        Expect(abr.GetCurrentBitrate() == 25000000, "a stream above what its picture is worth comes down at once");
        const size_t before = applied.size();
        abr.SetPictureCeiling(25000000);
        Expect(applied.size() == before, "the same ceiling again changes nothing");
        std::this_thread::sleep_for(std::chrono::milliseconds(3100));
        abr.ApplyWebRTCEstimatedBitrate(kCeiling);
        Expect(abr.GetCurrentBitrate() == 25000000, "a fast line does not lift it above the picture");
        abr.SetSessionBitrateLimit(45000000);
        std::this_thread::sleep_for(std::chrono::milliseconds(3100));
        for (int i = 0; i < 8; ++i) abr.ApplyWebRTCEstimatedBitrate(kCeiling);
        Expect(abr.GetCurrentBitrate() == 45000000, "a bitrate picked by hand may be higher");
        abr.SetSessionBitrateLimit(0);
        abr.ApplyWebRTCEstimatedBitrate(kCeiling);
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        abr.ApplyWebRTCEstimatedBitrate(kCeiling);
        Expect(abr.GetCurrentBitrate() == 25000000, "back to automatic, back under the picture's ceiling");
        abr.Terminate();
    }
    {
        ABREngine abr;
        std::vector<uint32_t> applied;
        InitLikeWebRTC(abr, applied);
        abr.StartWebRTCEstimate(40000000);
        abr.UpdateSessionStats(1, 1, 0.0f, 0, 0.0f, 0);
        ABREngine::WebRTCStats report{};
        for (int i = 0; i < 200; ++i) abr.OnWebRTCStats(1, report);
        report.packetLossRate = 0.375f;
        abr.OnWebRTCStats(1, report);
        const auto cut = abr.GetCurrentBitrate();
        Expect(cut < 40000000 && cut >= kFloor, "loss cuts immediately even without a new GCC estimate");
        for (int i = 0; i < 20; ++i) abr.ApplyWebRTCEstimatedBitrate(kCeiling);
        abr.OnWebRTCStats(1, report);
        Expect(applied.size() == 2 && abr.GetCurrentBitrate() == cut,
               "a burst of callbacks does not compound a receiver loss step");
        abr.ApplyWebRTCEstimatedBitrate(5000000);
        Expect(abr.GetCurrentBitrate() == 5000000 && abr.PollEstimateRestart() == 0,
               "real congestion still accepts lower network estimates and cancels recovery");
        abr.StartWebRTCEstimate(kStart);
        abr.OnWebRTCStats(1, report);
        Expect(abr.GetCurrentBitrate() < kStart, "receiver cooldown does not leak to the next stream");
        abr.Terminate();
    }
    {
        ABREngine abr;
        std::vector<uint32_t> applied;
        InitLikeWebRTC(abr, applied);

        abr.StartWebRTCEstimate(kStart);
        Expect(applied == std::vector<uint32_t>{static_cast<uint32_t>(kStart)},
               "the encoder is on the start rate before any feedback arrives");

        // The first estimate seen on the live server.
        abr.ApplyWebRTCEstimatedBitrate(8196942);
        Expect(applied.size() == 1, "an estimate near the start rate does not reconfigure the encoder");

        abr.ApplyWebRTCEstimatedBitrate(20000000);
        Expect(applied.size() == 1, "the rate does not climb within the upshift dwell");

        abr.ApplyWebRTCEstimatedBitrate(3000000);
        Expect(applied.size() == 2 && applied.back() == 3000000,
               "a collapse right after the start is followed at once");

        abr.StartWebRTCEstimate(kStart);
        Expect(applied.back() == kStart, "the next session does not inherit the last one's rate");
        abr.Terminate();
    }
    {
        ABREngine abr;
        std::vector<uint32_t> applied;
        InitLikeWebRTC(abr, applied);
        abr.StartWebRTCEstimate(100);
        abr.StartWebRTCEstimate(900000000);
        abr.StartWebRTCEstimate(0);
        Expect(applied == std::vector<uint32_t>({static_cast<uint32_t>(kFloor), static_cast<uint32_t>(kCeiling)}),
               "the start rate is bounded, and zero is ignored");
        abr.Terminate();
    }

    {
        ABREngine abr;
        std::vector<uint32_t> applied;
        InitLikeWebRTC(abr, applied);
        abr.StartWebRTCEstimate(kStart);

        abr.SetSessionBitrateLimit(5000000);
        Expect(applied.back() == 5000000 && abr.GetCurrentBitrate() == 5000000,
               "a player limit below the current rate applies at once");
        abr.ApplyWebRTCEstimatedBitrate(20000000);
        Expect(abr.GetCurrentBitrate() == 5000000, "a high estimate does not pass the player limit");
        abr.ApplyWebRTCEstimatedBitrate(2000000);
        Expect(abr.GetCurrentBitrate() == 2000000, "congestion still goes below the player limit");

        abr.SetSessionBitrateLimit(900000000);
        Expect(abr.GetCurrentBitrate() == 2000000, "raising the limit waits for the network estimate");
        abr.SetSessionBitrateLimit(1);
        Expect(abr.GetCurrentBitrate() == kFloor, "the limit never goes below the session minimum");

        abr.StartWebRTCEstimate(kStart);
        Expect(abr.GetCurrentBitrate() == kStart, "the next session does not inherit the limit");
        abr.Terminate();
    }

    {
        // Seen live: after a collapse to 1.5 Mbps the target went back to 7.2 Mbps
        // while the network estimate was 1.6 Mbps.
        ABREngine abr;
        std::vector<uint32_t> applied;
        InitLikeWebRTC(abr, applied);
        abr.StartWebRTCEstimate(kStart);
        const auto feed = [&abr](int64_t bps) {
            abr.ApplyWebRTCEstimatedBitrate(bps);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        };
        for (int i = 0; i < 8; ++i) feed(8000000);
        feed(1500000);
        Expect(abr.GetCurrentBitrate() == kFloor, "the collapse is followed");
        applied.clear();
        std::this_thread::sleep_for(std::chrono::milliseconds(3100));   // upshift dwell
        feed(1600000);
        feed(1650000);
        for (const uint32_t bps : applied)
            Expect(bps <= 1650000, "recovery follows the new estimates, not the average before the collapse");
        abr.Terminate();
    }

    Expect(LastViewerLeaves(true).bitrates == std::vector<int64_t>{kCeiling},
           "AMD behaviour: the ceiling is restored when QoS controls the bitrate");
    const QoSCalls webrtc = LastViewerLeaves(false);
    Expect(webrtc.bitrates.empty(), "a leaving viewer does not raise a WebRTC encoder to the ceiling");
    Expect(webrtc.fps == 1, "the frame rate is still restored");

    if (g_failures == 0)
        std::cout << "bitrate_policy_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
