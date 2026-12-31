// When a session counts as "no game running", and what the player is told.
#include "../sdk/util/seat/GameWatch.h"

#include <iostream>

using namespace nsdk::util::seat;

namespace
{
    int g_failures = 0;

    void Expect(bool condition, const std::string& what)
    {
        if (condition) return;
        ++g_failures;
        std::cerr << "FAIL: " << what << "\n";
    }

    constexpr int64_t kMinute = 60'000;

    void Programs()
    {
        for (const char* game : {
                 "F:\\SteamLibrary\\steamapps\\common\\Cyberpunk 2077\\bin\\x64\\Cyberpunk2077.exe",
                 "F:\\Games\\Hogwarts Legacy\\Phoenix\\Binaries\\Win64\\HogwartsLegacy.exe",
                 "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Hades\\x64\\Hades.exe",
                 "C:\\Program Files\\Epic Games\\Fortnite\\FortniteGame\\Binaries\\Win64\\FortniteClient-Win64-Shipping.exe",
                 "C:\\GOG Games\\The Witcher 3\\bin\\x64\\witcher3.exe",
                 "c:/xboxgames/Forza/Content/forza.exe" })
            Expect(IsGameProgram(game), std::string("a game: ") + game);
        for (const char* other : {
                 "C:\\Program Files (x86)\\Steam\\steam.exe",
                 "C:\\Program Files (x86)\\Epic Games\\Launcher\\Portal\\Binaries\\Win64\\EpicGamesLauncher.exe",
                 "F:\\SteamLibrary\\steamapps\\common\\Cyberpunk 2077\\_CommonRedist\\vcredist\\vc_redist.x64.exe",
                 "F:\\SteamLibrary\\steamapps\\common\\Steamworks Shared\\_CommonRedist\\DirectX\\DXSETUP.exe",
                 "F:\\Games\\Hades\\UnityCrashHandler64.exe", "F:\\Games\\Red Dead\\Launcher.exe",
                 "F:\\Games\\Apex\\EasyAntiCheat\\EasyAntiCheat_EOS_Setup.exe",
                 "C:\\Windows\\explorer.exe", "C:\\Users\\Player\\Downloads\\game.exe", "F:\\Games\\readme.txt", "", "game.exe", "F:\\" })
            Expect(!IsGameProgram(other), std::string("not a game: ") + other);
    }

    void Countdown()
    {
        GameWatch watch;
        watch.Begin("s1", 0, 5 * kMinute);
        Expect(watch.State() == GameState::WAITING && watch.SecondsLeft(0) == 300, "starts with the full time");
        Expect(!watch.Update(1000, false) && watch.SecondsLeft(1000) == 299, "counts down");
        watch.Begin("s1", 2 * kMinute, 5 * kMinute);
        Expect(watch.SecondsLeft(2 * kMinute) == 180, "a reconnect does not reset the countdown");
        Expect(!watch.Update(5 * kMinute - 1, false) && watch.SecondsLeft(5 * kMinute - 1) == 1, "the last second");
        Expect(watch.Update(5 * kMinute, false) && watch.State() == GameState::TIMED_OUT && watch.SecondsLeft(5 * kMinute) == 0, "time is up");
        Expect(!watch.Update(5 * kMinute + 1000, true) && watch.State() == GameState::TIMED_OUT, "too late");
        watch.Begin("s2", 6 * kMinute, 5 * kMinute);
        Expect(watch.State() == GameState::WAITING && watch.SecondsLeft(6 * kMinute) == 300, "the next session starts fresh");
    }

    void Playing()
    {
        GameWatch watch;
        watch.Begin("s1", 0, 5 * kMinute);
        Expect(watch.Update(4 * kMinute, true) && watch.State() == GameState::RUNNING, "a game was started in time");
        Expect(!watch.Update(90 * kMinute, true), "it may run as long as it likes");
        Expect(!watch.Update(90 * kMinute + 14'000, false) && !watch.Update(90 * kMinute + 14'500, true), "a game may restart itself");
        Expect(watch.Update(90 * kMinute + 30'000, false) && watch.State() == GameState::WAITING, "closed");
        Expect(watch.SecondsLeft(90 * kMinute + 30'000) == 300, "with the full time to start another");
        Expect(watch.Update(91 * kMinute, true) && watch.State() == GameState::RUNNING, "another one");
    }

    void Message()
    {
        GameWatch watch;
        watch.Begin("s1", 0, 5 * kMinute);
        Expect(watch.Message(1000) == std::array<uint8_t, 7>{ 0xD0, 1, 1, 0x2B, 0x01, 0x2C, 0x01 }, "299 of 300 seconds");
        watch.Update(2000, true);
        Expect(watch.Message(2000) == std::array<uint8_t, 7>{ 0xD0, 1, 2, 0, 0, 0x2C, 0x01 }, "running");
    }
}

int main()
{
    Programs();
    Countdown();
    Playing();
    Message();
    if (g_failures == 0) std::cout << "game_watch_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
