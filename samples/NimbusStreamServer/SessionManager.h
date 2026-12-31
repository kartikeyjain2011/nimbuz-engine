// MIT License -- Copyright (c) 2025 NimbusPlay
//
// SessionManager -- Game session lifecycle management for NimbusStreamServer
//
// AMD ref: RemoteDesktopServer::OnConnectionRequest / OnClientDisconnected
// NVIDIA GFN pattern: single daemon manages game launch + stream lifecycle
//
// Responsibilities:
//   - Launch games via systemd template unit (nimbus-game@.service)
//   - Track game PID for NvFBC target_pid capture
//   - Stop games on client disconnect
//   - Report session state to control plane via heartbeat
//
// This replaces the Go vm-agent's session/manager.go on Linux.
// Per NVIDIA/AMD/Sunshine/Parsec architecture: NO separate agent process.

#pragma once

#include <string>
#include <atomic>
#include <mutex>
#include <chrono>
#include <functional>

namespace nsdk
{

// Session state machine (matches AMD's RemoteDesktopServer lifecycle)
//
// NOTE: do NOT name any enumerator ERROR. On Windows <windows.h> (wingdi.h)
// defines `ERROR` as a preprocessor macro (#define ERROR 0), which would turn
// `ERROR` here into `0` and produce a cascade of syntax errors in this header
// and every TU that includes it (the server build pulls in <windows.h>).
enum class SessionState
{
    IDLE,           // No session, waiting for connection
    LAUNCHING,      // Game is starting (systemctl start nimbus-game@...)
    STREAMING,      // Game running + client connected + pipeline active
    STOPPING,       // Tearing down (systemctl stop nimbus-game@...)
    FAILED          // Unrecoverable error, needs restart
};

const char* SessionStateToString(SessionState state);

struct SessionInfo
{
    std::string sessionId;
    std::string gameName;
    std::string gamePath;        // Escaped path for systemd unit instantiation
    std::string launcher;       // "gamescope" | "native" | "proton"
    int         gamePid = 0;    // Read from /run/nimbus/game.pid
    int         width = 1920;
    int         height = 1080;
    int         refreshRate = 60;
    std::chrono::steady_clock::time_point startedAt;
};

class SessionManager
{
public:
    SessionManager();
    ~SessionManager();

    // -- Game Lifecycle (AMD: OnConnectionRequest -> game start) ---------------

    // Launch a game via systemd template unit.
    // Calls: systemctl start nimbus-game@{escaped_path}.service
    // Then polls /run/nimbus/game.pid for the Gamescope PID.
    // Returns true if game started successfully within timeout.
    bool LaunchGame(const std::string& sessionId,
                    const std::string& gameName,
                    const std::string& gamePath,
                    const std::string& launcher,
                    int width, int height, int refreshRate);

    // Stop the current game session.
    // Calls: systemctl stop nimbus-game@{escaped_path}.service
    // Cleans up PID file and resets state to IDLE.
    bool StopGame();

    // -- State Queries --------------------------------------------------------

    SessionState GetState() const { return m_state.load(); }
    const SessionInfo& GetSessionInfo() const { return m_session; }
    int GetGamePid() const { return m_session.gamePid; }
    bool IsStreaming() const { return m_state.load() == SessionState::STREAMING; }
    bool IsIdle() const { return m_state.load() == SessionState::IDLE; }

    // Called by ServerApp when WebRTC client connects and pipeline starts
    void OnStreamingStarted();

    // Called by ServerApp when WebRTC client disconnects
    void OnStreamingStopped();

private:
    // Check if a game identifier is a Flatpak app ID (reverse-DNS notation)
    // Per docs.flatpak.org conventions: com.vendor.AppName (dots, no slashes)
    static bool IsFlatpakAppId(const std::string& id);

    // Escape a file path for systemd unit instantiation
    // Per systemd.unit(5): "/" -> "-", other specials -> \xHH
    static std::string SystemdEscapePath(const std::string& path);

    // Read game PID from /run/nimbus/game.pid (written by nimbus-game@.service)
    // Polls with timeout. Returns 0 on failure.
    int WaitForGamePid(int timeoutMs = 10000);

    // Execute a systemctl command and return exit code
    int SystemctlExec(const std::string& action, const std::string& unit);

private:
    std::atomic<SessionState>   m_state{SessionState::IDLE};
    SessionInfo                 m_session;
    mutable std::mutex          m_mutex;
    std::string                 m_activeUnit;  // e.g. "nimbus-game@opt-games-superkart.service"
};

} // namespace nsdk