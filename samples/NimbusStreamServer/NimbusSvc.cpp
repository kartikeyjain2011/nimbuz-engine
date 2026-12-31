// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/**
 * @file samples/NimbusStreamServer/NimbusSvc.cpp
 * @brief Handles launching NimbusStreamServer.exe into user sessions as SYSTEM
 *
 * 1:1 clone of Sunshine's tools/sunshinesvc.cpp adapted for NimbusStreamServer.
 * Runs as a Windows service under LocalSystem, duplicates its token into the
 * active console session, and launches NimbusStreamServer.exe on winsta0\default
 * with a job object for orphan cleanup. Handles session changes (WTS_CONSOLE_CONNECT)
 * by gracefully terminating and relaunching in the new session.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <format>
#include <map>
#include <string>
#include <fstream>
#include <Windows.h>
#include <WtsApi32.h>

// PROC_THREAD_ATTRIBUTE_JOB_LIST is currently missing from MinGW headers
#ifndef PROC_THREAD_ATTRIBUTE_JOB_LIST
  #define PROC_THREAD_ATTRIBUTE_JOB_LIST ProcThreadAttributeValue(13, FALSE, TRUE, FALSE)
#endif

SERVICE_STATUS_HANDLE service_status_handle;
SERVICE_STATUS service_status;
HANDLE stop_event;
HANDLE session_change_event;

constexpr auto SERVICE_NAME = L"NimbusStreamService";

// Program files are in %ProgramFiles%\Nimbuz\StreamHost\<version>, everything that
// changes is here. Install-NimbuzHost.ps1 creates both and sets who may write.
constexpr auto SESSION_ENV_PATH = "C:\\ProgramData\\Nimbuz\\Config\\session.env";
constexpr auto PUBLIC_IP_PATH = "C:\\ProgramData\\Nimbuz\\Config\\public-ip.txt";
constexpr auto SEAT_STATE_PATH = L"C:\\ProgramData\\Nimbuz\\State\\seat.state";
constexpr auto LOG_PATH = L"C:\\ProgramData\\Nimbuz\\Logs\\stream-host.log";
constexpr auto PREVIOUS_LOG_PATH = L"C:\\ProgramData\\Nimbuz\\Logs\\stream-host.previous.log";

DWORD WINAPI HandlerEx(DWORD dwControl, DWORD dwEventType, LPVOID lpEventData, LPVOID lpContext) {
  switch (dwControl) {
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;

    case SERVICE_CONTROL_SESSIONCHANGE:
      // If a new session connects to the console, restart NimbusStreamServer
      // to allow it to spawn inside the new console session.
      if (dwEventType == WTS_CONSOLE_CONNECT) {
        SetEvent(session_change_event);
      }
      return NO_ERROR;

    case SERVICE_CONTROL_PRESHUTDOWN:
      // The system is shutting down
    case SERVICE_CONTROL_STOP:
      // Let SCM know we're stopping in up to 30 seconds
      service_status.dwCurrentState = SERVICE_STOP_PENDING;
      service_status.dwControlsAccepted = 0;
      service_status.dwWaitHint = 30 * 1000;
      SetServiceStatus(service_status_handle, &service_status);

      // Trigger ServiceMain() to start cleanup
      SetEvent(stop_event);
      return NO_ERROR;

    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

HANDLE CreateJobObjectForChildProcess() {
  HANDLE job_handle = CreateJobObjectW(nullptr, nullptr);
  if (!job_handle) {
    return nullptr;
  }

  JOBOBJECT_EXTENDED_LIMIT_INFORMATION job_limit_info = {};

  // Kill NimbusStreamServer.exe when the final job object handle is closed (which will happen if we terminate unexpectedly).
  // This ensures we don't leave an orphaned NimbusStreamServer.exe running with an inherited handle to our log file.
  job_limit_info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;

  // Allow NimbusStreamServer.exe to use CREATE_BREAKAWAY_FROM_JOB when spawning processes to ensure they can live beyond
  // the lifetime of NimbusSvc.exe. This avoids unexpected user data loss if we crash or are killed.
  job_limit_info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_BREAKAWAY_OK;

  if (!SetInformationJobObject(job_handle, JobObjectExtendedLimitInformation, &job_limit_info, sizeof(job_limit_info))) {
    CloseHandle(job_handle);
    return nullptr;
  }

  return job_handle;
}

LPPROC_THREAD_ATTRIBUTE_LIST AllocateProcThreadAttributeList(DWORD attribute_count) {
  SIZE_T size;
  InitializeProcThreadAttributeList(nullptr, attribute_count, 0, &size);

  auto list = (LPPROC_THREAD_ATTRIBUTE_LIST) HeapAlloc(GetProcessHeap(), 0, size);
  if (list == nullptr) {
    return nullptr;
  }

  if (!InitializeProcThreadAttributeList(list, attribute_count, 0, &size)) {
    HeapFree(GetProcessHeap(), 0, list);
    return nullptr;
  }

  return list;
}

HANDLE DuplicateTokenForSession(DWORD console_session_id) {
  HANDLE current_token;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE, &current_token)) {
    return nullptr;
  }

  // Duplicate our own LocalSystem token
  HANDLE new_token;
  if (!DuplicateTokenEx(current_token, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &new_token)) {
    CloseHandle(current_token);
    return nullptr;
  }

  CloseHandle(current_token);

  // Change the duplicated token to the console session ID
  if (!SetTokenInformation(new_token, TokenSessionId, &console_session_id, sizeof(console_session_id))) {
    CloseHandle(new_token);
    return nullptr;
  }

  return new_token;
}

HANDLE OpenLogFileHandle() {
  MoveFileExW(LOG_PATH, PREVIOUS_LOG_PATH, MOVEFILE_REPLACE_EXISTING);

  // The file handle must be inheritable for our child process to use it
  SECURITY_ATTRIBUTES security_attributes = {sizeof(security_attributes), nullptr, TRUE};

  return CreateFileW(LOG_PATH, GENERIC_WRITE, FILE_SHARE_READ, &security_attributes, CREATE_ALWAYS, 0, nullptr);
}

bool RunTerminationHelper(HANDLE console_token, DWORD pid) {
  WCHAR module_path[MAX_PATH];
  GetModuleFileNameW(nullptr, module_path, _countof(module_path));
  std::wstring command;

  command += L'"';
  command += module_path;
  command += L'"';
  command += std::format(L" --terminate {}", pid);

  STARTUPINFOW startup_info = {};
  startup_info.cb = sizeof(startup_info);
  startup_info.lpDesktop = (LPWSTR) L"winsta0\\default";

  // Execute ourselves as a detached process in the user session with the --terminate argument.
  // This will allow us to attach to NimbusStreamServer's console and send it a Ctrl-C event.
  PROCESS_INFORMATION process_info;
  if (!CreateProcessAsUserW(console_token, module_path, (LPWSTR) command.c_str(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS, nullptr, nullptr, &startup_info, &process_info)) {
    return false;
  }

  // Wait for the termination helper to complete
  WaitForSingleObject(process_info.hProcess, INFINITE);

  // Check the exit status of the helper process
  DWORD exit_code;
  GetExitCodeProcess(process_info.hProcess, &exit_code);

  // Cleanup handles
  CloseHandle(process_info.hProcess);
  CloseHandle(process_info.hThread);

  // If the helper process returned 0, it succeeded
  return exit_code == 0;
}

// Game seat driver profiles (nimbus_drs.exe, next to this binary). DRS writes
// need SYSTEM, so this runs in the service's own context rather than the
// console user's. Output goes to the stream log; a failure only costs the
// frame caps, never the stream.
DWORD RunSeatDriverProfiles(HANDLE log_file_handle, const std::string &fps) {
  WCHAR module_path[MAX_PATH];
  GetModuleFileNameW(nullptr, module_path, _countof(module_path));
  std::wstring tool = module_path;
  tool = tool.substr(0, tool.find_last_of(L'\\') + 1) + L"nimbus_drs.exe";
  std::wstring command = L"\"" + tool + L"\" session --fps " + std::wstring(fps.begin(), fps.end());

  SIZE_T attribute_size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
  std::string attribute_buffer(attribute_size, '\0');
  STARTUPINFOEXW startup_info = {};
  startup_info.StartupInfo.cb = sizeof(startup_info);
  startup_info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup_info.StartupInfo.hStdOutput = log_file_handle;
  startup_info.StartupInfo.hStdError = log_file_handle;
  startup_info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(&attribute_buffer[0]);
  if (!InitializeProcThreadAttributeList(startup_info.lpAttributeList, 1, 0, &attribute_size)) {
    return GetLastError();
  }
  UpdateProcThreadAttribute(startup_info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &log_file_handle, sizeof(log_file_handle), nullptr, nullptr);

  PROCESS_INFORMATION process_info;
  DWORD exit_code = ERROR_FILE_NOT_FOUND;
  if (CreateProcessW(tool.c_str(), &command[0], nullptr, nullptr, TRUE,
                     CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                     (LPSTARTUPINFOW) &startup_info, &process_info)) {
    // Waiting out the full 30 seconds here would overrun the stop time HandlerEx
    // gives the SCM, so a service stop ends the wait. The tool is left to finish
    // on its own rather than killed while it may be saving driver settings.
    const HANDLE wait_objects[] = {process_info.hProcess, stop_event};
    const DWORD wait_result = WaitForMultipleObjects(_countof(wait_objects), wait_objects, FALSE, 30000);
    if (wait_result != WAIT_OBJECT_0 && wait_result != WAIT_OBJECT_0 + 1) {
      TerminateProcess(process_info.hProcess, WAIT_TIMEOUT);
      WaitForSingleObject(process_info.hProcess, 5000);
    }
    GetExitCodeProcess(process_info.hProcess, &exit_code);
    CloseHandle(process_info.hProcess);
    CloseHandle(process_info.hThread);
  } else {
    exit_code = GetLastError();
  }
  DeleteProcThreadAttributeList(startup_info.lpAttributeList);
  return exit_code;
}

// ── Per-session stream configuration ──────────────────────────────────────────
// cloudbase-init does NOT put the session's KEY=VALUE pairs in this service's
// environment. kubevirt-session.service.ts (buildWindowsUserData) renders them
// into an ASCII file, and every other in-guest consumer reads that file:
// _nv_session_display.ps1, nimbus-native-launcher.ps1, _vm_session_network.ps1.
// GetEnvironmentVariable would always come back empty here, so we read the file
// — the same mechanism already used above for public-ip.txt. The names look
// env-style because the Linux golden image mounts the same file through
// systemd's EnvironmentFile=/etc/nimbus/session.env, where they really are
// environment variables.
// int32, because ServerApp parses --resolution with std::stoi. This is an
// overflow guard, not a policy ceiling: the 7680x4320 limit and the per-codec
// NVENC limits live in ServerApp.cpp (kMaxResolutionW/H, InitVideoCodec) and
// stay there so there is one source of truth.
constexpr long long kMaxDimension = 2147483647;

// ServerConfig::maxFps, the ceiling the server allows players to switch to when
// it is started without --max-fps. Keep in step with ServerConfig.h.
constexpr int kServerDefaultMaxFps = 240;

// Pause before relaunching NimbusStreamServer.exe. Doubles while it keeps
// failing early, and resets once it has run for kStableRunMs.
constexpr DWORD kRestartDelayMinMs = 3000;
constexpr DWORD kRestartDelayMaxMs = 30000;
constexpr ULONGLONG kStableRunMs = 60000;

DWORD NextRestartDelay(DWORD current) {
  return current >= kRestartDelayMaxMs / 2 ? kRestartDelayMaxMs : current * 2;
}

// The BFF sends the same "<height>p" tokens the pickers use — see
// streamPreferences.ts and LocalPreferences.RESOLUTIONS — and
// kubevirt-session.service.ts writes them into RESOLUTION verbatim, so "1080p",
// not "1920x1080", is what normally arrives.
static const struct {
  const char *token;
  const char *mode;
} kResolutionTokens[] = {
  {"720p", "1280x720"},
  {"1080p", "1920x1080"},
  {"1440p", "2560x1440"},
  {"2160p", "3840x2160"},
};

std::string TrimAscii(const std::string &text) {
  const auto b = text.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) {
    return {};
  }
  const auto e = text.find_last_not_of(" \t\r\n");
  return text.substr(b, e - b + 1);
}

std::map<std::string, std::string> ReadSessionEnv() {
  std::map<std::string, std::string> values;

  std::ifstream file(SESSION_ENV_PATH);
  if (!file) {
    return values;
  }

  std::string line;
  while (std::getline(file, line)) {
    const auto eq = line.find('=');
    if (eq == std::string::npos) {
      continue;
    }
    auto key = TrimAscii(line.substr(0, eq));
    if (key.empty() || key.front() == '#') {
      continue;
    }
    values[key] = TrimAscii(line.substr(eq + 1));
  }

  return values;
}

// Digits only — no sign, whitespace or suffix — and bounded, so a long run of
// digits cannot wrap. Returns false where std::stoi/std::stoll would throw:
// ServerApp parses --fps and --bitrate without a try/catch, so handing it an
// out-of-range number would take the server down instead of degrading.
bool ParsePositiveInt(const std::string &text, long long max, long long &out) {
  if (text.empty() || text.size() > 19) {
    return false;
  }

  long long value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return false;
    }
    value = value * 10 + (c - '0');
    if (value > max) {
      return false;
    }
  }

  if (value <= 0) {
    return false;
  }

  out = value;
  return true;
}

// Accepts a "<height>p" token or an explicit "<width>x<height>". Matches the
// structural half of ParseResolutionArg in ServerApp.cpp: positive, even
// dimensions (4:2:0 chroma subsampling).
bool ParseSessionResolution(const std::string &text, std::string &out, std::string &error) {
  for (const auto &entry : kResolutionTokens) {
    if (text == entry.token) {
      out = entry.mode;
      return true;
    }
  }

  const auto sep = text.find('x');
  if (sep == std::string::npos) {
    error = "expected <width>x<height>, or one of 720p/1080p/1440p/2160p";
    return false;
  }

  long long w = 0, h = 0;
  if (!ParsePositiveInt(text.substr(0, sep), kMaxDimension, w) ||
      !ParsePositiveInt(text.substr(sep + 1), kMaxDimension, h)) {
    error = "width and height must be positive whole numbers";
    return false;
  }
  if ((w % 2) != 0 || (h % 2) != 0) {
    error = "width and height must be even (4:2:0 chroma subsampling)";
    return false;
  }

  out = std::to_string(w) + "x" + std::to_string(h);
  return true;
}

// ServerApp::InitVideoCodec accepts exactly h264, hevc or av1 and FAILS to start
// on anything else, but selectVideoCodec() in the BFF emits "h265". Without this
// translation a HEVC-capable browser would write CODEC=h265 and take the stream
// server down rather than merely picking the wrong codec.
bool NormalizeSessionCodec(const std::string &text, std::string &out) {
  std::string lower;
  lower.reserve(text.size());
  for (const char c : text) {
    lower.push_back((c >= 'A' && c <= 'Z') ? (char) (c - 'A' + 'a') : c);
  }

  if (lower == "h264" || lower == "avc") {
    out = "h264";
    return true;
  }
  if (lower == "h265" || lower == "hevc") {
    out = "hevc";
    return true;
  }
  // av1 is deliberately not accepted: ServerApp would encode it, but
  // WebRTCServerSessionImpl::SetupVideoChain only builds H.264 and H.265 chains,
  // so the player would get no video. Rejecting it keeps the H.264 default.
  return false;
}

// A service has no console, so the only durable place to explain a rejected
// value is the log file the child already inherits for its own stdout/stderr.
void LogToStreamLog(HANDLE log_file_handle, const std::string &message) {
  if (log_file_handle == nullptr || log_file_handle == INVALID_HANDLE_VALUE) {
    return;
  }

  const std::string line = "[NimbusSvc] " + message + "\r\n";
  DWORD written = 0;
  WriteFile(log_file_handle, line.c_str(), (DWORD) line.size(), &written, nullptr);
}

VOID WINAPI ServiceMain(DWORD dwArgc, LPTSTR *lpszArgv) {
  service_status_handle = RegisterServiceCtrlHandlerExW(SERVICE_NAME, HandlerEx, nullptr);
  if (service_status_handle == nullptr) {
    // Nothing we can really do here but terminate ourselves
    ExitProcess(GetLastError());
    return;
  }

  // Tell SCM we're starting
  service_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  service_status.dwServiceSpecificExitCode = 0;
  service_status.dwWin32ExitCode = NO_ERROR;
  service_status.dwWaitHint = 0;
  service_status.dwControlsAccepted = 0;
  service_status.dwCheckPoint = 0;
  service_status.dwCurrentState = SERVICE_START_PENDING;
  SetServiceStatus(service_status_handle, &service_status);

  // Create a manual-reset stop event
  stop_event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
  if (stop_event == nullptr) {
    // Tell SCM we failed to start
    service_status.dwWin32ExitCode = GetLastError();
    service_status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(service_status_handle, &service_status);
    return;
  }

  // Create an auto-reset session change event
  session_change_event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  if (session_change_event == nullptr) {
    // Tell SCM we failed to start
    service_status.dwWin32ExitCode = GetLastError();
    service_status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(service_status_handle, &service_status);
    return;
  }

  auto log_file_handle = OpenLogFileHandle();
  if (log_file_handle == INVALID_HANDLE_VALUE) {
    // Tell SCM we failed to start
    service_status.dwWin32ExitCode = GetLastError();
    service_status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(service_status_handle, &service_status);
    return;
  }

  // We can use a single STARTUPINFOEXW for all the processes that we launch
  STARTUPINFOEXW startup_info = {};
  startup_info.StartupInfo.cb = sizeof(startup_info);
  startup_info.StartupInfo.lpDesktop = (LPWSTR) L"winsta0\\default";
  startup_info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup_info.StartupInfo.hStdInput = nullptr;
  startup_info.StartupInfo.hStdOutput = log_file_handle;
  startup_info.StartupInfo.hStdError = log_file_handle;

  // Allocate an attribute list with space for 2 entries
  startup_info.lpAttributeList = AllocateProcThreadAttributeList(2);
  if (startup_info.lpAttributeList == nullptr) {
    // Tell SCM we failed to start
    service_status.dwWin32ExitCode = GetLastError();
    service_status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(service_status_handle, &service_status);
    return;
  }

  // Only allow NimbusStreamServer.exe to inherit the log file handle, not all inheritable handles
  UpdateProcThreadAttribute(startup_info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &log_file_handle, sizeof(log_file_handle), nullptr, nullptr);

  // Tell SCM we're running (and stoppable now)
  service_status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE;
  service_status.dwCurrentState = SERVICE_RUNNING;
  SetServiceStatus(service_status_handle, &service_status);

  // Loop every 3 seconds (longer after repeated early failures) until the stop event is set or NimbusStreamServer.exe is running
  DWORD restart_delay_ms = kRestartDelayMinMs;
  while (WaitForSingleObject(stop_event, restart_delay_ms) != WAIT_OBJECT_0) {
    auto console_session_id = WTSGetActiveConsoleSessionId();
    if (console_session_id == 0xFFFFFFFF) {
      // No console session yet
      continue;
    }

    auto console_token = DuplicateTokenForSession(console_session_id);
    if (console_token == nullptr) {
      continue;
    }

    // Job objects cannot span sessions, so we must create one for each process
    auto job_handle = CreateJobObjectForChildProcess();
    if (job_handle == nullptr) {
      CloseHandle(console_token);
      continue;
    }

    // Start NimbusStreamServer.exe inside our job object
    UpdateProcThreadAttribute(startup_info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job_handle, sizeof(job_handle), nullptr, nullptr);

    // Build environment block with GStreamer paths prepended
    // (NimbusStreamServer needs GStreamer for WebRTC transport)
    LPVOID env_block = nullptr;
    {
      // Get current environment and prepend GStreamer to PATH
      auto current_env = GetEnvironmentStringsW();
      // Calculate size of current environment block
      LPCWSTR p = current_env;
      while (*p) { p += wcslen(p) + 1; }
      size_t env_size = (p - current_env + 1) * sizeof(WCHAR);
      // We'll just pass the current environment — GStreamer should already be in system PATH
      // or NimbusStreamServer handles it internally via the GST_PLUGIN_PATH env var
      FreeEnvironmentStringsW(current_env);
    }

    PROCESS_INFORMATION process_info;
    // SR-IOV direct-VM topology: --public-ip is the VM's OCI public IP (the
    // address that 1:1-NAT maps to its private IP on the SR-IOV NIC). The OCI
    // ephemeral public IP changes whenever the VM reschedules onto a new VF, so
    // we resolve it at launch time: NIMBUS_PUBLIC_IP from session.env (this
    // session's own VNIC, applied below) wins, then public-ip.txt.
    // With neither, --public-ip is omitted: any fixed default would advertise
    // some other VM's address.
    // NO --public-port: local UDP bind port == externally-reachable public port
    // (no NodePort remap), so RewriteHostCandidate rewrites only the IP.
    std::string public_ip;
    std::string public_ip_source;
    {
      std::ifstream pf(PUBLIC_IP_PATH);
      if (pf) {
        std::string line;
        std::getline(pf, line);
        const auto b = line.find_first_not_of(" \t\r\n");
        const auto e = line.find_last_not_of(" \t\r\n");
        if (b != std::string::npos) {
          public_ip = line.substr(b, e - b + 1);
          public_ip_source = "public-ip.txt";
        }
      }
    }
    // The player-visible ceiling, not a forced wire rate. NVENC filler data is
    // disabled for WebRTC and the sender applies GCC/ABR from real transport
    // feedback, so static content may use far less while the session can still
    // reach the ceiling when the network and game require it. A prior hard-coded
    // 5 Mbps here silently overrode the requested quality ceiling and made the
    // test page report 1-3 Mbps even on a healthy path.
    //
    // These four were literals until now, which meant the client's choice reached
    // session.env and stopped there. Anything absent or malformed keeps the
    // literal it replaced, so a VM that supplies nothing still comes up exactly
    // as it does today: 1080p60 H.264 at 20 Mbps. Every value is rebuilt from a
    // validated parse rather than pasted through, so session.env cannot smuggle
    // extra arguments into this command line.
    std::string codec = "h264";
    std::string fps = "60";
    std::string max_fps;  // empty: NimbusStreamServer's own --max-fps default
    std::string max_resolution;  // empty: its --max-resolution default
    std::string resolution = "1920x1080";
    std::string bitrate = "20000000";
    bool game_seat = false;
    {
      const auto session_env = ReadSessionEnv();
      const auto value_of = [&](const char *key) -> std::string {
        const auto it = session_env.find(key);
        return it == session_env.end() ? std::string() : it->second;
      };

      // Cloud Gaming VMs run the game seat instead of a desktop; Cloud PC
      // keeps full keyboard input and has no seat to watch.
      game_seat = value_of("CHANNEL") == "CLOUD_GAMING";

      const std::string session_ip = value_of("NIMBUS_PUBLIC_IP");
      if (!session_ip.empty()) {
        if (session_ip.find_first_not_of("0123456789.") == std::string::npos) {
          public_ip = session_ip;
          public_ip_source = "session.env";
        } else {
          LogToStreamLog(log_file_handle, "ignoring NIMBUS_PUBLIC_IP \"" + session_ip + "\" (expected an IPv4 address)");
        }
      }
      if (public_ip.empty()) {
        LogToStreamLog(log_file_handle, "WARNING: no public IP in session.env (NIMBUS_PUBLIC_IP) or public-ip.txt; host ICE candidates will carry the private address");
      } else {
        LogToStreamLog(log_file_handle, "public ip: " + public_ip + " (from " + public_ip_source + ")");
      }

      const std::string raw_resolution = value_of("RESOLUTION");
      if (!raw_resolution.empty()) {
        std::string mode, error;
        if (ParseSessionResolution(raw_resolution, mode, error)) {
          resolution = mode;
        } else {
          LogToStreamLog(log_file_handle, "ignoring RESOLUTION \"" + raw_resolution + "\" (" + error + "); keeping 1920x1080");
        }
      }

      // Plan ceiling for in-session size switching.
      const std::string raw_max_resolution = value_of("MAX_RESOLUTION");
      if (!raw_max_resolution.empty()) {
        std::string mode, error;
        if (ParseSessionResolution(raw_max_resolution, mode, error)) {
          max_resolution = mode;
        } else {
          LogToStreamLog(log_file_handle, "ignoring MAX_RESOLUTION \"" + raw_max_resolution + "\" (" + error + "); keeping the server default");
        }
      }

      const std::string raw_fps = value_of("FPS");
      if (!raw_fps.empty()) {
        long long value = 0;
        if (ParsePositiveInt(raw_fps, 1000, value)) {
          fps = std::to_string(value);
        } else {
          LogToStreamLog(log_file_handle, "ignoring FPS \"" + raw_fps + "\" (expected a positive integer up to 1000); keeping 60");
        }
      }

      // Plan ceiling for in-session frame-rate switching.
      const std::string raw_max_fps = value_of("MAX_FPS");
      if (!raw_max_fps.empty()) {
        long long value = 0;
        if (ParsePositiveInt(raw_max_fps, 1000, value)) {
          max_fps = std::to_string(value);
        } else {
          LogToStreamLog(log_file_handle, "ignoring MAX_FPS \"" + raw_max_fps + "\" (expected a positive integer up to 1000); keeping the server default");
        }
      }

      const std::string raw_bitrate = value_of("MAX_BITRATE");
      if (!raw_bitrate.empty()) {
        long long value = 0;
        if (ParsePositiveInt(raw_bitrate, 1000000000, value)) {
          bitrate = std::to_string(value);
        } else {
          LogToStreamLog(log_file_handle, "ignoring MAX_BITRATE \"" + raw_bitrate + "\" (expected positive bits per second up to 1000000000); keeping 20000000");
        }
      }

      // The BFF's selectVideoCodec() emits "h265", which ServerApp::InitVideoCodec
      // rejects outright rather than falling back, so the normalisation to "hevc"
      // is what keeps a HEVC-capable browser from failing the server to start.
      // An unrecognised value keeps the H.264 default rather than propagating.
      const std::string raw_codec = value_of("CODEC");
      if (!raw_codec.empty()) {
        std::string normalized;
        if (NormalizeSessionCodec(raw_codec, normalized)) {
          codec = normalized;
        } else {
          LogToStreamLog(log_file_handle, "ignoring CODEC \"" + raw_codec + "\" (supported: h264, h265/hevc); keeping " + codec);
        }
      }

      LogToStreamLog(log_file_handle,
          "stream config: codec=" + codec + " fps=" + fps + " max_fps=" + (max_fps.empty() ? "default" : max_fps) +
          " resolution=" + resolution + " max_resolution=" + (max_resolution.empty() ? "default" : max_resolution) +
          " bitrate=" + bitrate +
          " game_seat=" + (game_seat ? "on" : "off"));

      // ServerApp reads SIGNALING_URL / WORKER_TOKEN / SESSION_ID from getenv,
      // never from session.env and never from argv (tokens must not appear in
      // process listings). cloudbase-init writes the file and does not put
      // those pairs in this service's environment, so CreateProcessAsUser
      // would otherwise spawn a worker that stays in embedded :8443 mode
      // while the browser joins the regional gateway — no offer, "unable
      // to access WebRTC". Copy the file values into our process env; the
      // child inherits them via lpEnvironment=nullptr.
      static const char *kPassEnv[] = {
        "SIGNALING_URL", "WORKER_TOKEN", "SESSION_ID", "STREAM_CONTROL_TOKEN",
        "STREAM_TICKET_SECRET", "GAME_START_TIMEOUT_S", "NIMBUS_VM_ID", "NIMBUS_HOST_ID", "REGION",
      };
      std::string passed;
      for (const char *key : kPassEnv) {
        const std::string val = value_of(key);
        if (val.empty()) {
          continue;
        }
        SetEnvironmentVariableA(key, val.c_str());
        if (!passed.empty()) {
          passed += ",";
        }
        passed += key;
      }
      if (!passed.empty()) {
        LogToStreamLog(log_file_handle, "injected session.env into process env: " + passed);
      }
    }

    // The driver reads profiles when a process starts, so the cap is the
    // highest rate the session may switch to, not the rate it starts at. Same
    // rule as ServerAppWin: the --max-fps ceiling, never below the starting fps.
    if (game_seat) {
      const int start_fps = std::stoi(fps);
      const int ceiling_fps = max_fps.empty() ? kServerDefaultMaxFps : std::stoi(max_fps);
      const std::string cap = std::to_string(ceiling_fps > start_fps ? ceiling_fps : start_fps);
      const DWORD rc = RunSeatDriverProfiles(log_file_handle, cap);
      LogToStreamLog(log_file_handle, "seat driver profiles: frame cap " + cap + ", nimbus_drs exit " + std::to_string(rc));

      // Stopping: don't launch a server only to terminate it again.
      if (WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
        CloseHandle(console_token);
        CloseHandle(job_handle);
        break;
      }
    }

    // Each value is ASCII by construction after validation, so widening is exact.
    const auto widen = [](const std::string &s) { return std::wstring(s.begin(), s.end()); };

    std::wstring command_line =
        L"NimbusStreamServer.exe --transport webrtc --port 8443 --signaling-path /ws "
        L"--codec " + widen(codec) + L" --fps " + widen(fps) +
        (max_fps.empty() ? std::wstring() : L" --max-fps " + widen(max_fps)) +
        (max_resolution.empty() ? std::wstring() : L" --max-resolution " + widen(max_resolution)) +
        L" --resolution " + widen(resolution) + L" --bitrate " + widen(bitrate) +
        (public_ip.empty() ? std::wstring() : L" --public-ip " + widen(public_ip)) +
        L" --min-media-port 47998 --max-media-port 48020 --max-clients 1"
        // Auto policy maps the browser source class onto matching native HID:
        // Xbox → ViGEm XInput (Xbox HID if ViGEm is missing), DualShock 4 →
        // 054C:05C4, DualSense → 054C:0CE6. Other standard-mapped pads (third
        // party, no trusted family match) become a ViGEm Xbox 360 pad.
        L" --gamepad-type auto --generic-gamepad-policy x360"
        L" --legacy-gamepad-policy reject --dualsense-native on"
        L" --dualsense-ds4-compatibility on" +
        // Written by nimbus-native-launcher.ps1 -Supervise in the game seat.
        (game_seat ? std::wstring(L" --block-system-keys --seat-state-file ") + SEAT_STATE_PATH
                   : std::wstring());

    // ABOVE_NORMAL: a Steam download at ~1 Gbps saturates every vCPU at normal
    // priority and starves capture, encode and the WebRTC pipeline threads
    // (frame drops, and offers that miss their TWCC negotiation window).
    if (!CreateProcessAsUserW(console_token, L"NimbusStreamServer.exe",
        &command_line[0],
        nullptr, nullptr, TRUE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | ABOVE_NORMAL_PRIORITY_CLASS, nullptr, nullptr, (LPSTARTUPINFOW) &startup_info, &process_info)) {
      const DWORD error = GetLastError();
      restart_delay_ms = NextRestartDelay(restart_delay_ms);
      LogToStreamLog(log_file_handle, "could not launch NimbusStreamServer.exe: error " + std::to_string(error) + "; retrying in " + std::to_string(restart_delay_ms) + " ms");
      CloseHandle(console_token);
      CloseHandle(job_handle);
      continue;
    }
    const ULONGLONG child_started_at = GetTickCount64();

    // WAIT_FAILED and abandoned waits must terminate the service loop rather
    // than reading an indeterminate value after the switch.
    bool still_running = false;
    do {
      // Wait for the stop event to be set, NimbusStreamServer.exe to terminate, or the console session to change
      const HANDLE wait_objects[] = {stop_event, process_info.hProcess, session_change_event};
      switch (WaitForMultipleObjects(_countof(wait_objects), wait_objects, FALSE, INFINITE)) {
        case WAIT_OBJECT_0 + 2:
          if (WTSGetActiveConsoleSessionId() == console_session_id) {
            // The active console session didn't actually change. Let NimbusStreamServer keep running.
            still_running = true;
            continue;
          }
          // Fall-through to terminate NimbusStreamServer.exe and start it again.
        case WAIT_OBJECT_0:
          // The service is shutting down, so try to gracefully terminate NimbusStreamServer.exe.
          // If it doesn't terminate in 20 seconds, we will forcefully terminate it.
          if (!RunTerminationHelper(console_token, process_info.dwProcessId) ||
              WaitForSingleObject(process_info.hProcess, 20000) != WAIT_OBJECT_0) {
            // If it won't terminate gracefully, kill it now
            TerminateProcess(process_info.hProcess, ERROR_PROCESS_ABORTED);
          }
          restart_delay_ms = kRestartDelayMinMs;
          still_running = false;
          break;

        case WAIT_OBJECT_0 + 1:
          {
            // NimbusStreamServer terminated itself.

            DWORD exit_code = 0;
            if (GetExitCodeProcess(process_info.hProcess, &exit_code) && exit_code == ERROR_SHUTDOWN_IN_PROGRESS) {
              // NimbusStreamServer is asking for us to shut down, so gracefully stop ourselves.
              SetEvent(stop_event);
            } else {
              const ULONGLONG uptime_ms = GetTickCount64() - child_started_at;
              restart_delay_ms = uptime_ms >= kStableRunMs ? kRestartDelayMinMs : NextRestartDelay(restart_delay_ms);
              LogToStreamLog(log_file_handle, "NimbusStreamServer.exe exited with code " + std::to_string(exit_code) + " after " + std::to_string(uptime_ms) + " ms; restarting in " + std::to_string(restart_delay_ms) + " ms");
            }
            still_running = false;
            break;
          }
      }
    } while (still_running);

    CloseHandle(process_info.hThread);
    CloseHandle(process_info.hProcess);
    CloseHandle(console_token);
    CloseHandle(job_handle);
  }

  // Let SCM know we've stopped
  service_status.dwCurrentState = SERVICE_STOPPED;
  SetServiceStatus(service_status_handle, &service_status);
}

// This will run in a child process in the user session
int DoGracefulTermination(DWORD pid) {
  // Attach to NimbusStreamServer's console
  if (!AttachConsole(pid)) {
    return GetLastError();
  }

  // Disable our own Ctrl-C handling
  SetConsoleCtrlHandler(nullptr, TRUE);

  // Send a Ctrl-C event to NimbusStreamServer
  if (!GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0)) {
    return GetLastError();
  }

  return 0;
}

int main(int argc, char *argv[]) {
  static const SERVICE_TABLE_ENTRYW service_table[] = {
    {(LPWSTR) SERVICE_NAME, ServiceMain},
    {nullptr, nullptr}
  };

  // Check if this is a reinvocation of ourselves to send Ctrl-C to NimbusStreamServer.exe
  if (argc == 3 && strcmp(argv[1], "--terminate") == 0) {
    return DoGracefulTermination(strtoul(argv[2], nullptr, 10));
  }

  // By default, services have their current directory set to %SYSTEMROOT%\System32.
  // We want to use the directory where NimbusStreamServer.exe is located.
  // NimbusSvc.exe and NimbusStreamServer.exe are in the same directory,
  // so we strip just the filename to get the correct working directory.
  WCHAR module_path[MAX_PATH];
  const auto length = GetModuleFileNameW(nullptr, module_path, _countof(module_path));
  if (!length || length >= _countof(module_path)) return ERROR_BAD_PATHNAME;
  auto last_sep = wcsrchr(module_path, '\\');
  if (!last_sep) return ERROR_BAD_PATHNAME;
  *last_sep = 0;
  if (!SetCurrentDirectoryW(module_path)) return GetLastError();

  // Trigger our ServiceMain()
  return StartServiceCtrlDispatcherW(service_table);
}
