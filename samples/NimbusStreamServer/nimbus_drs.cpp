/*
 * nimbus_drs - NVIDIA driver profile settings for the Cloud Gaming game seat,
 * built against the OFFICIAL NVIDIA NvAPI SDK (third_party/nvapi), Driver
 * Settings (DRS) API.
 *
 * GeForce NOW applies its per-title settings before the title starts; the seat
 * does the same at the driver level. Application profiles override the Base
 * Profile, so:
 *   - the Base Profile caps every process at the stream frame rate, and
 *   - each title in the signed seat profile table gets its own frame-rate cap
 *     (never above the stream rate), low-latency mode and VSync.
 *
 * Titles come from HKLM\SOFTWARE\Nimbuz\SeatDriver\Titles\<exe name>,
 * written by install-native-launcher-startup.ps1 from seat-profiles.psd1:
 *   FrameRateLimit       DWORD   0 = the stream rate, else the title's cap
 *   MaxPrerenderedFrames DWORD   0 = application controlled, 1 = low latency
 *   VSync                String  App | Off | On
 *
 * DRS writes need Administrator or SYSTEM. NimbusSvc runs "session" before it
 * starts the stream server; the driver reads profiles when a process starts.
 *
 * Refs: NVAPI Driver Settings (DRS) group
 *   https://docs.nvidia.com/nvapi/group__drsapi.html
 *   NVIDIA Driver Settings Programming Guide (profile precedence).
 *
 * Usage:
 *   nimbus_drs.exe session --fps 60
 *   nimbus_drs.exe show [--exe FortniteClient-Win64-Shipping.exe]
 *   nimbus_drs.exe reset --exe FortniteClient-Win64-Shipping.exe
 *
 * Exit 0 = success, 2 = usage, 3 = NvAPI unavailable, 4 = settings could not
 * be loaded or saved, 5 = saved but at least one title failed.
 * MIT License - Copyright (c) 2026 NimbusPlay.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

#include "nvapi.h"
#include "NvApiDriverSettings.h"

namespace {

const wchar_t* const kTitlesKey = L"SOFTWARE\\Nimbuz\\SeatDriver\\Titles";
// Titles the driver has no profile for get one of ours, named so "reset" can
// tell it apart from NVIDIA's predefined profiles.
const wchar_t* const kOwnProfilePrefix = L"Nimbus - ";
const NvU32 kMaxPrerenderedFrames = 8;

struct TitleSettings {
    std::wstring exe;
    NvU32 frameRateLimit = 0;
    NvU32 maxPrerenderedFrames = 0;
    std::wstring vsync = L"App";
};

const char* StatusStr(NvAPI_Status s)
{
    static char buf[96];
    NvAPI_ShortString sz = {0};
    if (NvAPI_GetErrorMessage(s, sz) == NVAPI_OK) {
        std::snprintf(buf, sizeof(buf), "%s", sz);
    } else {
        std::snprintf(buf, sizeof(buf), "status=%d", (int)s);
    }
    return buf;
}

std::string Narrow(const std::wstring& w)
{
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring Widen(const char* s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring out((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &out[0], n);
    return out;
}

std::wstring Lower(std::wstring s)
{
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

void CopyName(NvAPI_UnicodeString& dst, const std::wstring& src)
{
    std::memset(dst, 0, sizeof(dst));
    wcsncpy_s(reinterpret_cast<wchar_t*>(dst), NVAPI_UNICODE_STRING_MAX, src.c_str(), _TRUNCATE);
}

std::wstring FromName(const NvAPI_UnicodeString& src)
{
    return std::wstring(reinterpret_cast<const wchar_t*>(src));
}

// A bare executable name: no path, so nothing in the table can point the
// driver at a file outside the title's own process.
bool IsExeName(const std::wstring& s)
{
    if (s.size() < 5 || s.size() > 128 || !iswalnum(s[0])) return false;
    for (wchar_t c : s) {
        if (!(iswalnum(c) || c == L' ' || c == L'.' || c == L'_' || c == L'(' || c == L')' ||
              c == L'+' || c == L'-')) {
            return false;
        }
    }
    return _wcsicmp(s.c_str() + s.size() - 4, L".exe") == 0;
}

bool ReadDword(HKEY key, const wchar_t* name, NvU32& out)
{
    DWORD value = 0, size = sizeof(value);
    const LSTATUS rc = RegGetValueW(key, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (rc == ERROR_FILE_NOT_FOUND) return true;
    if (rc != ERROR_SUCCESS) return false;
    out = value;
    return true;
}

bool ReadString(HKEY key, const wchar_t* name, std::wstring& out)
{
    wchar_t value[32] = {0};
    DWORD size = sizeof(value);
    const LSTATUS rc = RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, value, &size);
    if (rc == ERROR_FILE_NOT_FOUND) return true;
    if (rc != ERROR_SUCCESS) return false;
    out = value;
    return true;
}

// A title that fails validation is skipped and counted; the others still apply.
std::vector<TitleSettings> ReadTitles(int& failures)
{
    std::vector<TitleSettings> titles;
    HKEY root = nullptr;
    const LSTATUS rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kTitlesKey, 0, KEY_READ | KEY_WOW64_64KEY, &root);
    if (rc == ERROR_FILE_NOT_FOUND) return titles;
    if (rc != ERROR_SUCCESS) {
        fprintf(stderr, "[nimbus-drs] cannot open HKLM\\%s (%ld)\n", Narrow(kTitlesKey).c_str(), (long)rc);
        ++failures;
        return titles;
    }
    for (DWORD i = 0;; ++i) {
        wchar_t name[256] = {0};
        DWORD nameLen = _countof(name);
        if (RegEnumKeyExW(root, i, name, &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;

        TitleSettings t;
        t.exe = name;
        HKEY key = nullptr;
        bool ok = IsExeName(t.exe) && RegOpenKeyExW(root, name, 0, KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS;
        if (ok) {
            ok = ReadDword(key, L"FrameRateLimit", t.frameRateLimit) &&
                 ReadDword(key, L"MaxPrerenderedFrames", t.maxPrerenderedFrames) &&
                 ReadString(key, L"VSync", t.vsync);
            RegCloseKey(key);
        }
        if (ok) {
            ok = t.frameRateLimit <= FRL_FPS_MAX && t.maxPrerenderedFrames <= kMaxPrerenderedFrames &&
                 (!_wcsicmp(t.vsync.c_str(), L"App") || !_wcsicmp(t.vsync.c_str(), L"Off") ||
                  !_wcsicmp(t.vsync.c_str(), L"On"));
        }
        if (!ok) {
            fprintf(stderr, "[nimbus-drs] skipping invalid title entry \"%s\"\n", Narrow(t.exe).c_str());
            ++failures;
            continue;
        }
        titles.push_back(t);
    }
    RegCloseKey(root);
    return titles;
}

NvAPI_Status SetDword(NvDRSSessionHandle session, NvDRSProfileHandle profile, NvU32 id, NvU32 value)
{
    auto setting = std::make_unique<NVDRS_SETTING>();
    setting->version = NVDRS_SETTING_VER;
    setting->settingId = id;
    setting->settingType = NVDRS_DWORD_TYPE;
    setting->u32CurrentValue = value;
    return NvAPI_DRS_SetSetting(session, profile, setting.get());
}

// Removes a user value; a predefined value comes back.
NvAPI_Status ClearSetting(NvDRSSessionHandle session, NvDRSProfileHandle profile, NvU32 id)
{
    const NvAPI_Status s = NvAPI_DRS_DeleteProfileSetting(session, profile, id);
    return s == NVAPI_SETTING_NOT_FOUND ? NVAPI_OK : s;
}

std::wstring ProfileName(NvDRSSessionHandle session, NvDRSProfileHandle profile, bool* predefined = nullptr)
{
    auto info = std::make_unique<NVDRS_PROFILE>();
    info->version = NVDRS_PROFILE_VER;
    if (NvAPI_DRS_GetProfileInfo(session, profile, info.get()) != NVAPI_OK) return L"?";
    if (predefined) *predefined = info->isPredefined != 0;
    return FromName(info->profileName);
}

NvAPI_Status FindTitleProfile(NvDRSSessionHandle session, const std::wstring& exe, bool create,
                              NvDRSProfileHandle& profile)
{
    const std::wstring appName = Lower(exe);
    NvAPI_UnicodeString name;
    CopyName(name, appName);
    auto app = std::make_unique<NVDRS_APPLICATION>();
    app->version = NVDRS_APPLICATION_VER;
    NvAPI_Status s = NvAPI_DRS_FindApplicationByName(session, name, &profile, app.get());
    if (s != NVAPI_EXECUTABLE_NOT_FOUND || !create) return s;

    auto info = std::make_unique<NVDRS_PROFILE>();
    info->version = NVDRS_PROFILE_VER;
    CopyName(info->profileName, kOwnProfilePrefix + appName);
    s = NvAPI_DRS_FindProfileByName(session, info->profileName, &profile);
    if (s == NVAPI_PROFILE_NOT_FOUND) s = NvAPI_DRS_CreateProfile(session, info.get(), &profile);
    if (s != NVAPI_OK) return s;

    auto created = std::make_unique<NVDRS_APPLICATION>();
    created->version = NVDRS_APPLICATION_VER;
    CopyName(created->appName, appName);
    CopyName(created->userFriendlyName, exe);
    return NvAPI_DRS_CreateApplication(session, profile, created.get());
}

NvAPI_Status ApplyTitle(NvDRSSessionHandle session, const TitleSettings& t, NvU32 streamFps)
{
    NvDRSProfileHandle profile = 0;
    NvAPI_Status s = FindTitleProfile(session, t.exe, true, profile);
    if (s != NVAPI_OK) return s;

    const NvU32 cap = (t.frameRateLimit == 0 || t.frameRateLimit > streamFps) ? streamFps : t.frameRateLimit;
    s = SetDword(session, profile, FRL_FPS_ID, cap);
    if (s != NVAPI_OK) return s;
    s = t.maxPrerenderedFrames ? SetDword(session, profile, PRERENDERLIMIT_ID, t.maxPrerenderedFrames)
                               : ClearSetting(session, profile, PRERENDERLIMIT_ID);
    if (s != NVAPI_OK) return s;
    if (!_wcsicmp(t.vsync.c_str(), L"Off")) s = SetDword(session, profile, VSYNCMODE_ID, VSYNCMODE_FORCEOFF);
    else if (!_wcsicmp(t.vsync.c_str(), L"On")) s = SetDword(session, profile, VSYNCMODE_ID, VSYNCMODE_FORCEON);
    else s = ClearSetting(session, profile, VSYNCMODE_ID);
    if (s != NVAPI_OK) return s;

    fprintf(stderr, "[nimbus-drs] %s: profile \"%s\" frame cap %u, max pre-rendered frames %s, vsync %s\n",
            Narrow(t.exe).c_str(), Narrow(ProfileName(session, profile)).c_str(), cap,
            t.maxPrerenderedFrames ? std::to_string(t.maxPrerenderedFrames).c_str() : "app",
            Narrow(t.vsync).c_str());
    return NVAPI_OK;
}

std::string DescribeSetting(NvDRSSessionHandle session, NvDRSProfileHandle profile, NvU32 id)
{
    auto setting = std::make_unique<NVDRS_SETTING>();
    setting->version = NVDRS_SETTING_VER;
    const NvAPI_Status s = NvAPI_DRS_GetSetting(session, profile, id, setting.get());
    if (s == NVAPI_SETTING_NOT_FOUND) return "not set";
    if (s != NVAPI_OK) return StatusStr(s);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%08X (%s)", setting->u32CurrentValue,
                  setting->isCurrentPredefined ? "predefined" : "user");
    return buf;
}

void ShowProfile(NvDRSSessionHandle session, NvDRSProfileHandle profile, const char* label)
{
    printf("%s: profile \"%s\"\n", label, Narrow(ProfileName(session, profile)).c_str());
    printf("  frame rate limiter    %s\n", DescribeSetting(session, profile, FRL_FPS_ID).c_str());
    printf("  max pre-rendered      %s\n", DescribeSetting(session, profile, PRERENDERLIMIT_ID).c_str());
    printf("  vsync                 %s\n", DescribeSetting(session, profile, VSYNCMODE_ID).c_str());
}

class DrsSession {
public:
    ~DrsSession()
    {
        if (handle_) NvAPI_DRS_DestroySession(handle_);
        if (initialized_) NvAPI_Unload();
    }
    int Open()
    {
        NvAPI_Status s = NvAPI_Initialize();
        if (s != NVAPI_OK) {
            fprintf(stderr, "[nimbus-drs] NvAPI_Initialize failed (%s)\n", StatusStr(s));
            return 3;
        }
        initialized_ = true;
        s = NvAPI_DRS_CreateSession(&handle_);
        if (s == NVAPI_OK) s = NvAPI_DRS_LoadSettings(handle_);
        if (s != NVAPI_OK) {
            fprintf(stderr, "[nimbus-drs] cannot load driver settings (%s)\n", StatusStr(s));
            return 4;
        }
        return 0;
    }
    int Save()
    {
        const NvAPI_Status s = NvAPI_DRS_SaveSettings(handle_);
        if (s != NVAPI_OK) {
            fprintf(stderr, "[nimbus-drs] cannot save driver settings (%s)\n", StatusStr(s));
            return 4;
        }
        return 0;
    }
    NvDRSSessionHandle get() const { return handle_; }

private:
    NvDRSSessionHandle handle_ = 0;
    bool initialized_ = false;
};

int RunSession(NvU32 fps)
{
    int failures = 0;
    const std::vector<TitleSettings> titles = ReadTitles(failures);

    DrsSession drs;
    if (const int rc = drs.Open()) return rc;

    NvDRSProfileHandle base = 0;
    NvAPI_Status s = NvAPI_DRS_GetBaseProfile(drs.get(), &base);
    if (s == NVAPI_OK) s = SetDword(drs.get(), base, FRL_FPS_ID, fps);
    if (s != NVAPI_OK) {
        fprintf(stderr, "[nimbus-drs] cannot set the base frame cap (%s)\n", StatusStr(s));
        return 4;
    }
    fprintf(stderr, "[nimbus-drs] base profile frame cap %u\n", fps);

    for (const TitleSettings& t : titles) {
        s = ApplyTitle(drs.get(), t, fps);
        if (s != NVAPI_OK) {
            fprintf(stderr, "[nimbus-drs] %s: not applied (%s)\n", Narrow(t.exe).c_str(), StatusStr(s));
            ++failures;
        }
    }

    if (const int rc = drs.Save()) return rc;
    printf("OK session fps=%u titles=%zu failed=%d\n", fps, titles.size(), failures);
    return failures ? 5 : 0;
}

int RunShow(const std::wstring& exe)
{
    int failures = 0;
    std::vector<TitleSettings> titles;
    if (exe.empty()) {
        titles = ReadTitles(failures);
    } else {
        TitleSettings t;
        t.exe = exe;
        titles.push_back(t);
    }

    DrsSession drs;
    if (const int rc = drs.Open()) return rc;

    NvDRSProfileHandle base = 0;
    if (NvAPI_DRS_GetBaseProfile(drs.get(), &base) == NVAPI_OK) ShowProfile(drs.get(), base, "base");
    for (const TitleSettings& t : titles) {
        NvDRSProfileHandle profile = 0;
        const NvAPI_Status s = FindTitleProfile(drs.get(), t.exe, false, profile);
        if (s == NVAPI_OK) {
            ShowProfile(drs.get(), profile, Narrow(t.exe).c_str());
        } else {
            printf("%s: %s\n", Narrow(t.exe).c_str(), StatusStr(s));
        }
    }
    return failures ? 5 : 0;
}

int RunReset(const std::wstring& exe)
{
    DrsSession drs;
    if (const int rc = drs.Open()) return rc;

    NvDRSProfileHandle profile = 0;
    NvAPI_Status s = FindTitleProfile(drs.get(), exe, false, profile);
    if (s == NVAPI_EXECUTABLE_NOT_FOUND) {
        printf("OK reset %s (no profile)\n", Narrow(exe).c_str());
        return 0;
    }
    if (s != NVAPI_OK) {
        fprintf(stderr, "[nimbus-drs] %s: %s\n", Narrow(exe).c_str(), StatusStr(s));
        return 5;
    }

    bool predefined = true;
    const std::wstring name = ProfileName(drs.get(), profile, &predefined);
    if (!predefined && name == kOwnProfilePrefix + Lower(exe)) {
        s = NvAPI_DRS_DeleteProfile(drs.get(), profile);
    } else {
        for (NvU32 id : {FRL_FPS_ID, PRERENDERLIMIT_ID, VSYNCMODE_ID}) {
            s = ClearSetting(drs.get(), profile, id);
            if (s != NVAPI_OK) break;
        }
    }
    if (s != NVAPI_OK) {
        fprintf(stderr, "[nimbus-drs] %s: reset failed (%s)\n", Narrow(exe).c_str(), StatusStr(s));
        return 5;
    }
    if (const int rc = drs.Save()) return rc;
    printf("OK reset %s\n", Narrow(exe).c_str());
    return 0;
}

int Usage()
{
    fprintf(stderr,
            "usage: nimbus_drs session --fps N\n"
            "       nimbus_drs show [--exe NAME.exe]\n"
            "       nimbus_drs reset --exe NAME.exe\n");
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) return Usage();
    const std::string command = argv[1];
    long fps = 0;
    std::wstring exe;
    for (int i = 2; i < argc; ++i) {
        if (!_stricmp(argv[i], "--fps") && i + 1 < argc) {
            char* end = nullptr;
            fps = std::strtol(argv[++i], &end, 10);
            if (!end || *end) fps = -1;
        } else if (!_stricmp(argv[i], "--exe") && i + 1 < argc) {
            exe = Widen(argv[++i]);
        } else {
            return Usage();
        }
    }

    if (command == "session") {
        if (fps < 1 || fps > (long)FRL_FPS_MAX) {
            fprintf(stderr, "[nimbus-drs] --fps must be 1..%u\n", (unsigned)FRL_FPS_MAX);
            return 2;
        }
        return RunSession((NvU32)fps);
    }
    if (!exe.empty() && !IsExeName(exe)) {
        fprintf(stderr, "[nimbus-drs] --exe must be a bare executable name\n");
        return 2;
    }
    if (command == "show") return RunShow(exe);
    if (command == "reset" && !exe.empty()) return RunReset(exe);
    return Usage();
}
