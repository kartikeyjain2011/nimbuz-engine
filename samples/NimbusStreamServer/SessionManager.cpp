// MIT License -- Copyright (c) 2025 NimbusPlay
//
// SessionManager -- Game session lifecycle via systemd template units
//
// AMD ref: RemoteDesktopServer manages session state transitions
// NVIDIA GFN: single daemon launches/stops games, no separate agent
//
// Deviation from AMD: AMD's session management is inline in RemoteDesktopServer.
// We factor it out for testability and separation of concerns. The interface
// (LaunchGame/StopGame/OnStreamingStarted/OnStreamingStopped) maps 1:1 to
// AMD's OnConnectionRequest/OnClientDisconnected/OnClientSubscribed callbacks.

#ifndef _WIN32

#include "SessionManager.h"

#include <iostream>
#include <fstream>
#include <sstream>
#include <thread>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

namespace nsdk
{

const char* SessionStateToString(SessionState state)
{
    switch (state)
    {
    case SessionState::IDLE:       return "idle";
    case SessionState::LAUNCHING:  return "launching";
    case SessionState::STREAMING:  return "streaming";
    case SessionState::STOPPING:   return "stopping";
    case SessionState::FAILED:     return "error";
    default:                       return "unknown";
    }
}

SessionManager::SessionManager() {}
SessionManager::~SessionManager() { StopGame(); }

// -- LaunchGame ---------------------------------------------------------------

bool SessionManager::LaunchGame(const std::string& sessionId,
                                const std::string& gameName,
                                const std::string& gamePath,
                                const std::string& launcher,
                                int width, int height, int refreshRate)
{
    std::lock_guard<std::mutex> lock(m_mutex);

    if (m_state.load() != SessionState::IDLE)
    {
        std::cerr << "[SessionManager] Cannot launch: state="
                  << SessionStateToString(m_state.load()) << "\n";
        return false;
    }

    m_state.store(SessionState::LAUNCHING);

    // Store session info
    m_session.sessionId = sessionId;
    m_session.gameName = gameName;
    m_session.gamePath = gamePath;
    m_session.launcher = launcher;
    m_session.width = width;
    m_session.height = height;
    m_session.refreshRate = refreshRate;
    m_session.gamePid = 0;
    m_session.startedAt = std::chrono::steady_clock::now();

    // Build systemd unit name: nimbus-game@{instance}.service
    // Two modes per GFN architecture (nvidia.com/en-us/geforce-now/open-source-licensing/):
    //   1. Flatpak app ID (e.g., "com.nimbus.superkart") -- used directly, no escaping
    //   2. Native path (e.g., "/opt/games/superkart") -- escaped per systemd.unit(5)
    std::string instance;
    if (IsFlatpakAppId(gamePath))
        instance = gamePath;  // Flatpak app IDs are valid systemd instance names
    else
        instance = SystemdEscapePath(gamePath);

    m_activeUnit = "nimbus-game@" + instance + ".service";

    std::cerr << "[SessionManager] Launching game: " << gameName
              << " unit=" << m_activeUnit << "\n";

    // Start the game via systemd
    int rc = SystemctlExec("start", m_activeUnit);
    if (rc != 0)
    {
        std::cerr << "[SessionManager] systemctl start failed: rc=" << rc << "\n";
        m_state.store(SessionState::FAILED);
        return false;
    }

    // Wait for game PID (nimbus-game@.service ExecStartPost writes /run/nimbus/game.pid)
    int pid = WaitForGamePid(15000);  // 15s timeout for shader compilation
    if (pid <= 0)
    {
        std::cerr << "[SessionManager] Game PID not found within timeout\n";
        // Don't fail -- game might still be starting (shader compilation)
        // NvFBC will capture the full scanout until target_pid is set
    }
    else
    {
        m_session.gamePid = pid;
        std::cerr << "[SessionManager] Game PID: " << pid << "\n";
    }

    // State transitions to STREAMING when OnStreamingStarted() is called
    // (after WebRTC client connects and pipeline starts)
    std::cerr << "[SessionManager] Game launched, waiting for client connection\n";
    return true;
}

// -- StopGame -----------------------------------------------------------------

bool SessionManager::StopGame()
{
    std::lock_guard<std::mutex> lock(m_mutex);

    if (m_state.load() == SessionState::IDLE)
        return true;  // Nothing to stop

    m_state.store(SessionState::STOPPING);

    if (!m_activeUnit.empty())
    {
        std::cerr << "[SessionManager] Stopping game: " << m_activeUnit << "\n";
        SystemctlExec("stop", m_activeUnit);
    }

    // Reset state
    m_session = SessionInfo{};
    m_activeUnit.clear();
    m_state.store(SessionState::IDLE);

    std::cerr << "[SessionManager] Session stopped, state=idle\n";
    return true;
}

// -- State Callbacks ----------------------------------------------------------

void SessionManager::OnStreamingStarted()
{
    SessionState expected = SessionState::LAUNCHING;
    m_state.compare_exchange_strong(expected, SessionState::STREAMING);
    std::cerr << "[SessionManager] Streaming started, state=streaming\n";
}

void SessionManager::OnStreamingStopped()
{
    // Client disconnected -- stop the game
    // AMD pattern: OnClientDisconnected -> cleanup
    StopGame();
}

// -- IsFlatpakAppId -----------------------------------------------------------
// Per Flatpak conventions (docs.flatpak.org/en/latest/conventions.html):
// App IDs use reverse-DNS notation: com.vendor.AppName
// They contain dots (at least 2) and no slashes.
// Valid: "com.nimbus.superkart", "org.freedesktop.Platform"
// Invalid: "/opt/games/superkart", "superkart"

bool SessionManager::IsFlatpakAppId(const std::string& id)
{
    if (id.empty() || id.find('/') != std::string::npos)
        return false;

    // Count dots -- need at least 2 for reverse-DNS (e.g., com.vendor.app)
    int dots = 0;
    for (char c : id)
    {
        if (c == '.')
            dots++;
    }
    return dots >= 2;
}

// -- SystemdEscapePath --------------------------------------------------------
// Per systemd.unit(5): systemd-escape converts paths for unit instantiation
// "/" at start is stripped, remaining "/" -> "-"
// This matches systemd-escape --path /opt/games/superkart -> "opt-games-superkart"

std::string SessionManager::SystemdEscapePath(const std::string& path)
{
    std::string result;
    result.reserve(path.size());

    // Strip leading "/"
    size_t start = 0;
    while (start < path.size() && path[start] == '/')
        start++;

    // Strip trailing "/"
    size_t end = path.size();
    while (end > start && path[end - 1] == '/')
        end--;

    for (size_t i = start; i < end; i++)
    {
        char c = path[i];
        if (c == '/')
            result += '-';
        else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_')
            result += c;
        else
        {
            // Hex escape: \xHH per systemd.unit(5)
            char hex[5];
            snprintf(hex, sizeof(hex), "\\x%02x", (unsigned char)c);
            result += hex;
        }
    }

    return result;
}

// -- WaitForGamePid -----------------------------------------------------------

int SessionManager::WaitForGamePid(int timeoutMs)
{
    const char* pidFile = "/run/nimbus/game.pid";
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(timeoutMs);

    while (std::chrono::steady_clock::now() < deadline)
    {
        std::ifstream f(pidFile);
        if (f.is_open())
        {
            int pid = 0;
            f >> pid;
            if (pid > 0)
                return pid;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }

    return 0;
}

// -- SystemctlExec ------------------------------------------------------------

int SessionManager::SystemctlExec(const std::string& action, const std::string& unit)
{
    // fork/exec -- no shell injection risk (unlike system())
    pid_t pid = fork();
    if (pid == 0)
    {
        // Child process -- exec systemctl directly
        execlp("systemctl", "systemctl", action.c_str(), unit.c_str(), nullptr);
        _exit(127);  // exec failed
    }
    else if (pid > 0)
    {
        // Parent -- wait for child
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status))
            return WEXITSTATUS(status);
        return -1;
    }
    else
    {
        // fork failed
        std::cerr << "[SessionManager] fork() failed: " << strerror(errno) << "\n";
        return -1;
    }
}

} // namespace nsdk

#endif // !_WIN32

// ════════════════════════════════════════════════════════════════════════════
// Windows implementation
//
// On Windows the systemd/Flatpak game-launch path does not apply — game launch
// is driven by the orchestrator (cloudbase-init / control plane), not by this
// daemon. SessionManager therefore provides a state-tracking implementation
// (no systemctl/fork) so the WebRTC server links and the streaming lifecycle
// callbacks (OnStreamingStarted/OnStreamingStopped) still work 1:1 with Linux.
// ════════════════════════════════════════════════════════════════════════════
#ifdef _WIN32

#include "SessionManager.h"

#include <iostream>

namespace nsdk
{

const char* SessionStateToString(SessionState state)
{
    switch (state)
    {
    case SessionState::IDLE:       return "idle";
    case SessionState::LAUNCHING:  return "launching";
    case SessionState::STREAMING:  return "streaming";
    case SessionState::STOPPING:   return "stopping";
    case SessionState::FAILED:     return "error";
    default:                       return "unknown";
    }
}

SessionManager::SessionManager() {}
SessionManager::~SessionManager() { StopGame(); }

bool SessionManager::LaunchGame(const std::string& sessionId,
                                const std::string& gameName,
                                const std::string& gamePath,
                                const std::string& launcher,
                                int width, int height, int refreshRate)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_state.load() != SessionState::IDLE)
        return false;

    m_session.sessionId   = sessionId;
    m_session.gameName    = gameName;
    m_session.gamePath    = gamePath;
    m_session.launcher    = launcher;
    m_session.width       = width;
    m_session.height      = height;
    m_session.refreshRate = refreshRate;
    m_session.gamePid     = 0;
    m_session.startedAt   = std::chrono::steady_clock::now();

    // On Windows the game process is launched by the orchestrator/control plane,
    // not by this daemon. We simply track the streaming lifecycle.
    m_state.store(SessionState::LAUNCHING);
    std::cerr << "[SessionManager] (win) session registered: " << gameName
              << " (launch handled by orchestrator)\n";
    return true;
}

bool SessionManager::StopGame()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_state.load() == SessionState::IDLE)
        return true;
    m_session = SessionInfo{};
    m_activeUnit.clear();
    m_state.store(SessionState::IDLE);
    std::cerr << "[SessionManager] (win) session stopped, state=idle\n";
    return true;
}

void SessionManager::OnStreamingStarted()
{
    SessionState expected = SessionState::LAUNCHING;
    m_state.compare_exchange_strong(expected, SessionState::STREAMING);
    std::cerr << "[SessionManager] (win) streaming started, state=streaming\n";
}

void SessionManager::OnStreamingStopped()
{
    StopGame();
}

// The systemd/PID helpers are Linux-only; provide minimal Windows definitions
// so any incidental reference still links. They are not used on Windows.
bool SessionManager::IsFlatpakAppId(const std::string&) { return false; }
std::string SessionManager::SystemdEscapePath(const std::string& path) { return path; }
int SessionManager::WaitForGamePid(int) { return 0; }
int SessionManager::SystemctlExec(const std::string&, const std::string&) { return -1; }

} // namespace nsdk

#endif // _WIN32