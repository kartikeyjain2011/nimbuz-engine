/*
 * NimbusStream SDK — Is a game running, and how long may the player still take?
 *
 * A game session holds a GPU machine and uses up the player's hours. When no
 * game is running for a while after the player connected, or after a game was
 * closed, the session ends. The player sees the time that is left:
 *
 *   server -> client  0xD0 [ver u8][state u8][seconds left u16][seconds allowed u16]   7 B
 *
 * It is sent every second, so a page that connects late or misses one is right
 * again at once.
 *
 * Header-only and free of platform code; the server supplies the program list.
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace nsdk::util::seat
{
    // A game's own program, as opposed to launchers, installers and helpers. Same
    // rules as Get-TitleProcess in infrastructure/windows-golden/nimbus-native-launcher.ps1:
    // games live on the game volume, launchers on the system drive. Games that
    // were installed on the system drive are recognised by their library folder.
    inline bool IsGameProgram(std::string path, char systemDrive = 'c')
    {
        std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) {
            return c == '/' ? '\\' : static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        });
        const auto has = [&path](std::string_view part) { return path.find(part) != std::string::npos; };
        if (path.size() < 4 || path[1] != ':' || path[2] != '\\') return false;

        const bool inLibrary = has("\\steamapps\\common\\") || has("\\gog games\\") || has("\\gog galaxy\\games\\") ||
                               has("\\xboxgames\\") || has("\\ubisoft game launcher\\games\\") || has("\\epic games\\");
        if (path[0] == systemDrive && !inLibrary) return false;

        for (const std::string_view folder : {
                 "\\_commonredist\\", "\\commonredist\\", "\\redist\\", "\\directx\\", "\\dxsetup\\", "\\installer\\",
                 "\\installers\\", "\\prerequisites\\", "\\__installer\\", "\\steamworks shared\\",
                 "\\steam controller configs\\", "\\steamvr\\", "\\epic games\\launcher\\",
                 "\\epic games\\epic online services\\", "\\easyanticheat\\", "\\battleye\\", "\\windows\\",
                 "\\$recycle.bin\\", "\\system volume information\\" })
            if (has(folder)) return false;

        std::string_view name = std::string_view(path).substr(path.find_last_of('\\') + 1);
        if (name.size() < 5 || name.substr(name.size() - 4) != ".exe") return false;
        name.remove_suffix(4);
        for (const std::string_view other : {
                 "epicgameslauncher", "epicwebhelper", "steam", "steamwebhelper", "steamservice", "upc", "ubisoftconnect",
                 "ubisoftgamelauncher", "uplaywebcore", "rockstarservice", "launcher", "launcherpatcher", "socialclubhelper",
                 "galaxyclient", "galaxyclientservice", "eadesktop", "eabackgroundservice", "origin", "originwebhelperservice",
                 "battle.net", "agent", "blizzarderror", "crashreportclient", "unitycrashhandler64", "unitycrashhandler32",
                 "vc_redist.x64", "vc_redist.x86", "vcredist_x64", "vcredist_x86", "dxsetup", "dotnetfx40_full_setup",
                 "ndp472-kb4054530-x86-x64-allos-enu", "ue4prereqsetup_x64", "ueprereqsetup_x64", "physx_systemsoftware",
                 "oalinst", "cleanup", "touchup", "easyanticheat", "easyanticheat_setup", "start_protected_game" })
            if (name == other) return false;
        return true;
    }

    enum class GameState : uint8_t
    {
        WAITING   = 1, // counting down
        RUNNING   = 2,
        TIMED_OUT = 3, // final: the session is ending
    };

    class GameWatch
    {
    public:
        static constexpr uint8_t kMessageTag = 0xD0;
        static constexpr uint8_t kMessageVersion = 1;
        // A launcher or an anti-cheat starter replaces its own process, and some
        // games restart once to apply their settings.
        static constexpr int64_t kClosedAfterMs = 15'000;

        // Starts the countdown for a session. The same session coming back after a
        // network drop goes on where it was.
        void Begin(const std::string& session, int64_t nowMs, int64_t allowedMs)
        {
            if (session == m_session && m_allowedMs == allowedMs) return;
            m_session = session;
            m_allowedMs = allowedMs;
            m_state = GameState::WAITING;
            m_waitingSinceMs = m_lastSeenMs = nowMs;
        }

        // About once a second. Returns true when the state changed.
        bool Update(int64_t nowMs, bool gameRunning)
        {
            const GameState before = m_state;
            if (gameRunning) m_lastSeenMs = nowMs;

            if (m_state == GameState::WAITING && gameRunning)
                m_state = GameState::RUNNING;
            else if (m_state == GameState::RUNNING && nowMs - m_lastSeenMs >= kClosedAfterMs)
            {
                // Closed: the full time again, to start another one.
                m_state = GameState::WAITING;
                m_waitingSinceMs = nowMs;
            }
            else if (m_state == GameState::WAITING && nowMs - m_waitingSinceMs >= m_allowedMs)
                m_state = GameState::TIMED_OUT;
            return m_state != before;
        }

        GameState State() const noexcept { return m_state; }

        // Rounded up, so the last second reads 1 and only the end reads 0.
        uint16_t SecondsLeft(int64_t nowMs) const
        {
            if (m_state != GameState::WAITING) return 0;
            const int64_t left = std::clamp<int64_t>(m_allowedMs - (nowMs - m_waitingSinceMs), 0, 65'535'000);
            return static_cast<uint16_t>((left + 999) / 1000);
        }

        std::array<uint8_t, 7> Message(int64_t nowMs) const
        {
            const uint16_t left = SecondsLeft(nowMs);
            const uint16_t allowed = static_cast<uint16_t>(std::clamp<int64_t>(m_allowedMs / 1000, 0, 65'535));
            return { kMessageTag, kMessageVersion, static_cast<uint8_t>(m_state),
                     static_cast<uint8_t>(left & 0xFF), static_cast<uint8_t>(left >> 8),
                     static_cast<uint8_t>(allowed & 0xFF), static_cast<uint8_t>(allowed >> 8) };
        }

    private:
        std::string m_session;
        GameState   m_state = GameState::WAITING;
        int64_t     m_allowedMs = 0;
        int64_t     m_waitingSinceMs = 0;
        int64_t     m_lastSeenMs = 0;
    };
}
