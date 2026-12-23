#include "common.h"
#include "desktop_layer.h"
#include "video_convert.h"
#include "video_pipeline.h"
#include "version.h"

#include <dwmapi.h>
#include <commdlg.h>
#include <codecapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <wtsapi32.h>

#include <cwchar>
#include <memory>

namespace {

constexpr wchar_t kControllerClass[] = L"VideoWallpaperController";
constexpr wchar_t kRenderClass[] = L"VideoWallpaperRender";
constexpr wchar_t kWindowTitle[] = L"Video Wallpaper";
constexpr UINT kMsgTray = WM_APP + 1;
constexpr UINT kTrayIconId = 1;
constexpr UINT kMenuPause = 1001;
constexpr UINT kMenuReload = 1002;
constexpr UINT kMenuExit = 1003;
constexpr UINT kMenuStartup = 1004;
constexpr UINT kMenuOpenConfig = 1005;
constexpr UINT kMonMenuEnableBase = 2000;
constexpr UINT kMonMenuVideoBase = 3000;
constexpr UINT kMonMenuCoverBase = 4000;
constexpr UINT kMonMenuContainBase = 5000;
constexpr UINT kMonMenuItemSpan = 1000;
constexpr int kHotkeyPause = 1;
constexpr int kHotkeyQuit = 2;
constexpr UINT kAppIconId = 101;
constexpr ULONGLONG kEnvCheckIntervalMs = 500;
constexpr ULONGLONG kLayerCheckIntervalMs = 1500;
constexpr ULONGLONG kReinitRetryIntervalMs = 1500;
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"VideoWallpaper";

// {6FE69556-704A-47A0-8F24-C28D936FDA47} — GUID_CONSOLE_DISPLAY_STATE.
const GUID kConsoleDisplayStateGuid = {
    0x6fe69556,
    0x704a,
    0x47a0,
    {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

enum class SceneStatus {
    Active, // at least one monitor scene is displaying the video
    Idle,   // every display is disabled by configuration; stay in the tray
    Failed, // enabled displays exist but no scene could be created
};

struct GlobalOptions {
    bool pauseOnBattery = true;
    bool pauseOnFullscreen = true;
    bool pauseOnCovered = true;
};

struct MonitorProfile {
    std::wstring sectionName;
    std::wstring monitorKey;
    std::wstring videoPath;
    bool cover = true;
    bool enabled = true;
    int priority = 0;
    bool pauseOnBattery = true;
    bool pauseOnFullscreen = true;
    bool pauseOnCovered = true;
};

struct MonitorChoice {
    int index = 0; // 1-based EnumDisplayMonitors order
    RECT monitor{};
    RECT work{};
    std::wstring device;
    std::wstring hardwareKey;
    std::wstring hardwareName;
    std::wstring hardwareDeviceId;
    bool primary = false;
};

struct MonitorInstance {
    MonitorProfile profile;
    MonitorChoice monitor;
    HWND render = nullptr;
    std::unique_ptr<VideoPipeline> pipeline;
    bool paused = false;
    bool pacingReset = true;
    bool hasNextDue = false;
    LARGE_INTEGER nextDue{};
};

GlobalOptions g_options;
std::vector<MonitorProfile> g_profiles;
std::vector<std::unique_ptr<MonitorInstance>> g_instances;
std::wstring g_configPath;
std::wstring g_defaultVideoPath;
bool g_defaultCover = true;
MonitorProfile g_fallbackProfile;
std::wstring g_commandLineVideoOverride;
std::wstring g_lastSceneError;
HWND g_controller = nullptr;
DesktopLayer g_layer;
HANDLE g_highResTimer = nullptr;
HPOWERNOTIFY g_powerNotify = nullptr;
HICON g_trayIcon = nullptr;
UINT g_msgTaskbarCreated = 0;
bool g_trayAdded = false;
bool g_userPaused = false;
bool g_locked = false;
bool g_displayOff = false;
bool g_suspended = false;
bool g_batteryActive = false;
bool g_fullscreenActive = false;
bool g_quit = false;
bool g_forceReinit = false;
bool g_reloadRequested = false;
LARGE_INTEGER g_qpcFreq{};
ULONGLONG g_lastEnvCheck = 0;
ULONGLONG g_lastLayerCheck = 0;
ULONGLONG g_lastReinitAttempt = 0;
int g_reinitFailures = 0;
bool g_messageBoxShown = false;
bool g_convertingVideo = false;
bool g_sceneIdle = false;

struct ScopedFlag {
    explicit ScopedFlag(bool& flag) : flag_(flag) { flag_ = true; }
    ~ScopedFlag() { flag_ = false; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;

private:
    bool& flag_;
};

std::wstring ToLower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(towlower(ch));
    });
    return value;
}

std::wstring Trim(std::wstring value) {
    const size_t first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) {
        return {};
    }
    const size_t last = value.find_last_not_of(L" \t\r\n");
    return value.substr(first, last - first + 1);
}

bool EqualsIgnoreCase(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool IsInteger(const std::wstring& value) {
    return !value.empty() &&
           std::all_of(value.begin(), value.end(), [](wchar_t ch) {
               return iswdigit(ch) != 0;
           });
}

std::wstring PathToString(const std::filesystem::path& path) {
    return path.lexically_normal().wstring();
}

bool ReadIniString(
    const std::wstring& section,
    const std::wstring& key,
    const wchar_t* defaultValue,
    wchar_t* buffer,
    DWORD bufferChars,
    const std::filesystem::path& iniPath) {
    GetPrivateProfileStringW(
        section.c_str(),
        key.c_str(),
        defaultValue,
        buffer,
        bufferChars,
        iniPath.c_str());
    return buffer[0] != L'\0';
}

std::vector<std::wstring> ReadSectionNames(const std::filesystem::path& iniPath) {
    std::vector<std::wstring> names;
    std::vector<wchar_t> buffer(65536, L'\0');
    const DWORD count = GetPrivateProfileSectionNamesW(
        buffer.data(), static_cast<DWORD>(buffer.size()), iniPath.c_str());
    if (count == 0) {
        return names;
    }
    const wchar_t* current = buffer.data();
    while (*current) {
        names.emplace_back(current);
        current += wcslen(current) + 1;
    }
    return names;
}

int MonitorKeyPriority(const std::wstring& key) {
    if (_wcsnicmp(key.c_str(), L"hw-", 3) == 0) {
        return 100;
    }
    if (EqualsIgnoreCase(key, L"primary")) {
        return 40;
    }
    if (IsInteger(key)) {
        return 30;
    }
    return 50;
}

bool IsHardwareMonitorKey(const std::wstring& key) {
    return _wcsnicmp(key.c_str(), L"hw-", 3) == 0;
}

std::wstring HashHardwareString(const std::wstring& value) {
    uint64_t hash = 1469598103934665603ULL;
    for (const wchar_t ch : value) {
        hash ^= static_cast<uint16_t>(ch);
        hash *= 1099511628211ULL;
    }
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"hw-%016llX", static_cast<unsigned long long>(hash));
    return buffer;
}

void PopulateHardwareIdentity(MonitorChoice& monitor) {
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    if (EnumDisplayDevicesW(monitor.device.c_str(), 0, &device, 0)) {
        monitor.hardwareName = device.DeviceString;
        monitor.hardwareDeviceId = device.DeviceID;
    }

    std::wstring source = monitor.hardwareDeviceId;
    if (source.empty()) {
        // Fallback for virtual/remote adapters without a monitor device ID.
        source = monitor.device + L"|" +
                 std::to_wstring(monitor.monitor.right - monitor.monitor.left) + L"x" +
                 std::to_wstring(monitor.monitor.bottom - monitor.monitor.top);
    }
    monitor.hardwareKey = HashHardwareString(source);
}

void LoadConfig(const std::wstring& commandLineVideoOverride) {
    const auto exeDir = GetExeDir();
    const auto iniPath = exeDir / L"config.ini";
    g_configPath = iniPath.wstring();
    g_profiles.clear();

    g_options.pauseOnBattery =
        GetPrivateProfileIntW(L"wallpaper", L"pause_on_battery", 1, iniPath.c_str()) != 0;
    g_options.pauseOnFullscreen =
        GetPrivateProfileIntW(L"wallpaper", L"pause_on_fullscreen", 1, iniPath.c_str()) != 0;
    g_options.pauseOnCovered =
        GetPrivateProfileIntW(L"wallpaper", L"pause_on_covered", 1, iniPath.c_str()) != 0;

    wchar_t value[2048]{};
    ReadIniString(L"wallpaper", L"video", L"media\\wallpaper-900p.mp4", value, _countof(value), iniPath);
    const std::wstring legacyVideo = value;
    {
        std::filesystem::path defaultVideoPath(legacyVideo);
        if (defaultVideoPath.is_relative()) {
            defaultVideoPath = exeDir / defaultVideoPath;
        }
        g_defaultVideoPath = PathToString(defaultVideoPath);
    }
    ReadIniString(L"wallpaper", L"monitor", L"primary", value, _countof(value), iniPath);
    const std::wstring legacyMonitor = value;
    ReadIniString(L"wallpaper", L"fill", L"cover", value, _countof(value), iniPath);
    const bool legacyCover = !EqualsIgnoreCase(ToLower(value), L"contain");
    g_defaultCover = legacyCover;
    g_fallbackProfile = MonitorProfile{};
    g_fallbackProfile.sectionName = L"default";
    g_fallbackProfile.monitorKey = L"*";
    g_fallbackProfile.videoPath = g_defaultVideoPath;
    g_fallbackProfile.cover = g_defaultCover;
    // An unconfigured display is unknown hardware. Never turn it on by default.
    g_fallbackProfile.enabled = false;
    g_fallbackProfile.priority = -1;
    g_fallbackProfile.pauseOnBattery = g_options.pauseOnBattery;
    g_fallbackProfile.pauseOnFullscreen = g_options.pauseOnFullscreen;
    g_fallbackProfile.pauseOnCovered = g_options.pauseOnCovered;

    auto makeProfile = [&](const std::wstring& sectionName,
                           const std::wstring& monitorKey,
                           const std::wstring& rawVideo,
                           bool cover,
                           bool pauseOnBattery,
                           bool pauseOnFullscreen,
                           bool pauseOnCovered,
                           bool enabled,
                           int priority) {
        MonitorProfile profile;
        profile.sectionName = sectionName;
        profile.monitorKey = Trim(monitorKey);
        if (profile.monitorKey.empty()) {
            profile.monitorKey = L"primary";
        }
        if (!rawVideo.empty()) {
            std::filesystem::path videoPath(rawVideo);
            if (videoPath.is_relative()) {
                videoPath = exeDir / videoPath;
            }
            profile.videoPath = PathToString(videoPath);
        } else {
            profile.videoPath.clear();
        }
        profile.cover = cover;
        profile.enabled = enabled;
        profile.priority = priority;
        profile.pauseOnBattery = pauseOnBattery;
        profile.pauseOnFullscreen = pauseOnFullscreen;
        profile.pauseOnCovered = pauseOnCovered;
        return profile;
    };

    if (!commandLineVideoOverride.empty()) {
        g_profiles.push_back(makeProfile(
            L"command-line",
            legacyMonitor,
            commandLineVideoOverride,
            legacyCover,
            g_options.pauseOnBattery,
            g_options.pauseOnFullscreen,
            g_options.pauseOnCovered,
            true,
            MonitorKeyPriority(legacyMonitor)));
    } else {
        bool sawMonitorSection = false;
        for (const std::wstring& section : ReadSectionNames(iniPath)) {
            if (_wcsnicmp(section.c_str(), L"monitor:", 8) != 0) {
                continue;
            }
            sawMonitorSection = true;
            const std::wstring key = Trim(section.substr(8));
            if (key.empty()) {
                Logf(L"Config: ignored empty monitor section");
                continue;
            }
            // Only a hardware section may enable its monitor. Generic primary/index/device
            // sections are content defaults; their "enabled" value is intentionally ignored.
            const bool enabled =
                IsHardwareMonitorKey(key) &&
                GetPrivateProfileIntW(section.c_str(), L"enabled", 1, iniPath.c_str()) != 0;
            ReadIniString(section, L"video", L"", value, _countof(value), iniPath);
            const std::wstring video = value;
            ReadIniString(section, L"fill", L"cover", value, _countof(value), iniPath);
            const bool cover = !EqualsIgnoreCase(ToLower(value), L"contain");
            const bool pauseOnBattery =
                GetPrivateProfileIntW(section.c_str(), L"pause_on_battery",
                                      g_options.pauseOnBattery ? 1 : 0, iniPath.c_str()) != 0;
            const bool pauseOnFullscreen =
                GetPrivateProfileIntW(section.c_str(), L"pause_on_fullscreen",
                                      g_options.pauseOnFullscreen ? 1 : 0, iniPath.c_str()) != 0;
            const bool pauseOnCovered =
                GetPrivateProfileIntW(section.c_str(), L"pause_on_covered",
                                      g_options.pauseOnCovered ? 1 : 0, iniPath.c_str()) != 0;
            g_profiles.push_back(makeProfile(
                section,
                key,
                video,
                cover,
                pauseOnBattery,
                pauseOnFullscreen,
                pauseOnCovered,
                enabled,
                MonitorKeyPriority(key)));
        }

        // Backwards compatible single-monitor configuration.
        if (!sawMonitorSection) {
            // Legacy keys only supply content defaults; enablement still needs a hw section.
            g_profiles.push_back(makeProfile(
                L"wallpaper",
                legacyMonitor,
                legacyVideo,
                legacyCover,
                g_options.pauseOnBattery,
                g_options.pauseOnFullscreen,
                g_options.pauseOnCovered,
                false,
                MonitorKeyPriority(legacyMonitor)));
        }
    }

    Logf(
        L"Config: pause_on_battery=%d pause_on_fullscreen=%d pause_on_covered=%d; %zu monitor profile(s)",
        g_options.pauseOnBattery ? 1 : 0,
        g_options.pauseOnFullscreen ? 1 : 0,
        g_options.pauseOnCovered ? 1 : 0,
        g_profiles.size());
    for (const auto& profile : g_profiles) {
        Logf(
            L"Config: profile section=%s monitor=%s enabled=%d priority=%d video=%s fill=%s pause=(%d,%d,%d)",
            profile.sectionName.c_str(),
            profile.monitorKey.c_str(),
            profile.enabled ? 1 : 0,
            profile.priority,
            profile.videoPath.c_str(),
            profile.cover ? L"cover" : L"contain",
            profile.pauseOnBattery ? 1 : 0,
            profile.pauseOnFullscreen ? 1 : 0,
            profile.pauseOnCovered ? 1 : 0);
    }
}

bool CollectMonitors(std::vector<MonitorChoice>& monitors) {
    monitors.clear();
    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM lParam) -> BOOL {
            auto* out = reinterpret_cast<std::vector<MonitorChoice>*>(lParam);
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info)) {
                MonitorChoice choice;
                choice.index = static_cast<int>(out->size()) + 1;
                choice.monitor = info.rcMonitor;
                choice.work = info.rcWork;
                choice.device = info.szDevice;
                choice.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
                PopulateHardwareIdentity(choice);
                out->push_back(choice);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&monitors));
    return !monitors.empty();
}

bool FindMonitorByKey(
    const std::wstring& rawKey,
    const std::vector<MonitorChoice>& monitors,
    MonitorChoice& result) {
    const std::wstring key = Trim(rawKey);
    if (_wcsnicmp(key.c_str(), L"hw-", 3) == 0) {
        for (const auto& monitor : monitors) {
            if (EqualsIgnoreCase(key, monitor.hardwareKey)) {
                result = monitor;
                return true;
            }
        }
        return false;
    }
    if (key.empty() || EqualsIgnoreCase(key, L"primary")) {
        for (const auto& monitor : monitors) {
            if (monitor.primary) {
                result = monitor;
                return true;
            }
        }
        if (!monitors.empty()) {
            result = monitors.front();
            return true;
        }
        return false;
    }

    if (IsInteger(key)) {
        const int index = _wtoi(key.c_str());
        for (const auto& monitor : monitors) {
            if (monitor.index == index) {
                result = monitor;
                return true;
            }
        }
        return false;
    }

    for (const auto& monitor : monitors) {
        std::wstring shortDevice = monitor.device;
        if (shortDevice.rfind(L"\\\\.\\", 0) == 0) {
            shortDevice = shortDevice.substr(4);
        }
        if (EqualsIgnoreCase(key, monitor.device) || EqualsIgnoreCase(key, shortDevice)) {
            result = monitor;
            return true;
        }
    }
    return false;
}

std::wstring MonitorLabel(const MonitorChoice& monitor) {
    return L"Monitor " + std::to_wstring(monitor.index) + L" (" + monitor.device + L")";
}

std::wstring InstanceLabel(const MonitorInstance& instance) {
    return MonitorLabel(instance.monitor);
}

bool MonitorStillMatches(const MonitorInstance& instance) {
    std::vector<MonitorChoice> monitors;
    if (!CollectMonitors(monitors)) {
        return false;
    }
    // Match the concrete monitor this instance was built on. Do not resolve the
    // instance's profile key here: fallback instances have no real key, and even a
    // primary/index key can resolve to a different display after a topology change.
    for (const auto& current : monitors) {
        if (current.index != instance.monitor.index) {
            continue;
        }
        if (current.device != instance.monitor.device) {
            continue;
        }
        if (!EqualsIgnoreCase(current.hardwareKey, instance.monitor.hardwareKey)) {
            continue;
        }
        return EqualRect(&current.monitor, &instance.monitor.monitor) &&
               EqualRect(&current.work, &instance.monitor.work);
    }
    return false;
}

void PumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            g_quit = true;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

void WaitForMessages(DWORD timeoutMs) {
    MsgWaitForMultipleObjects(0, nullptr, FALSE, timeoutMs, QS_ALLINPUT);
    PumpMessages();
}

void WaitUntilQpc(LARGE_INTEGER target) {
    for (;;) {
        if (g_quit) {
            return;
        }
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (now.QuadPart >= target.QuadPart) {
            return;
        }
        const double remainingMs =
            static_cast<double>(target.QuadPart - now.QuadPart) * 1000.0 /
            static_cast<double>(g_qpcFreq.QuadPart);
        if (remainingMs <= 0.25) {
            return;
        }
        if (g_highResTimer) {
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(remainingMs * 10000.0);
            if (SetWaitableTimer(g_highResTimer, &due, 0, nullptr, nullptr, FALSE)) {
                MsgWaitForMultipleObjects(1, &g_highResTimer, FALSE, INFINITE, QS_ALLINPUT);
                PumpMessages();
                continue;
            }
        }
        Sleep(static_cast<DWORD>(remainingMs));
        PumpMessages();
    }
}

std::wstring WindowClassOf(HWND hwnd) {
    wchar_t buffer[256]{};
    GetClassNameW(hwnd, buffer, _countof(buffer));
    return buffer;
}

bool IsDesktopShellWindowClass(const std::wstring& className) {
    static const wchar_t* const kClasses[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Windows.UI.Core.CoreWindow",
        L"MultitaskingViewFrame",
        L"XamlExplorerHostIslandWindow",
        L"ForegroundStaging",
        L"ApplicationManager_DesktopShellWindow",
    };
    for (const wchar_t* cls : kClasses) {
        if (EqualsIgnoreCase(className, cls)) {
            return true;
        }
    }
    return false;
}

bool IsMonitorCovered(const RECT& work) {
    struct CoverageContext {
        RECT work{};
        double workArea = 0.0;
        bool covered = false;
    };
    CoverageContext context;
    context.work = work;
    context.workArea = static_cast<double>(work.right - work.left) *
                       static_cast<double>(work.bottom - work.top);
    if (context.workArea <= 0.0) {
        return false;
    }

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* ctx = reinterpret_cast<CoverageContext*>(lParam);
            if (ctx->covered) {
                return FALSE;
            }
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
                return TRUE;
            }
            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(
                    hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
                cloaked != 0) {
                return TRUE;
            }
            DWORD processId = 0;
            GetWindowThreadProcessId(hwnd, &processId);
            if (processId == GetCurrentProcessId()) {
                return TRUE;
            }
            if (IsDesktopShellWindowClass(WindowClassOf(hwnd))) {
                return TRUE;
            }
            RECT rect{};
            if (FAILED(DwmGetWindowAttribute(
                    hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect)))) {
                if (!GetWindowRect(hwnd, &rect)) {
                    return TRUE;
                }
            }
            RECT intersection{};
            if (!IntersectRect(&intersection, &rect, &ctx->work)) {
                return TRUE;
            }
            const double area =
                static_cast<double>(intersection.right - intersection.left) *
                static_cast<double>(intersection.bottom - intersection.top);
            if ((area / ctx->workArea) >= 0.95) {
                ctx->covered = true;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&context));
    return context.covered;
}

HICON LoadAppIcon(HINSTANCE instance) {
    HICON icon = LoadIconW(instance, MAKEINTRESOURCEW(kAppIconId));
    if (!icon) {
        icon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    return icon;
}

bool IsStartupEnabled() {
    DWORD type = 0;
    DWORD size = 0;
    return RegGetValueW(
               HKEY_CURRENT_USER,
               kRunKey,
               kRunValue,
               RRF_RT_REG_SZ,
               &type,
               nullptr,
               &size) == ERROR_SUCCESS;
}

bool SetStartupEnabled(bool enable) {
    if (!enable) {
        HKEY key = nullptr;
        LONG result = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key);
        if (result == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        if (result != ERROR_SUCCESS) {
            Logf(L"Startup: RegOpenKeyExW failed (%ld)", result);
            return false;
        }
        result = RegDeleteValueW(key, kRunValue);
        RegCloseKey(key);
        if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) {
            Logf(L"Startup: RegDeleteValueW failed (%ld)", result);
            return false;
        }
        Logf(L"Startup: disabled");
        return true;
    }

    HKEY key = nullptr;
    LONG result = RegCreateKeyExW(
        HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (result != ERROR_SUCCESS) {
        Logf(L"Startup: RegCreateKeyExW failed (%ld)", result);
        return false;
    }
    const std::wstring command = L"\"" + GetExePath().wstring() + L"\"";
    result = RegSetValueExW(
        key,
        kRunValue,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(command.c_str()),
        static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        Logf(L"Startup: RegSetValueExW failed (%ld)", result);
        return false;
    }
    Logf(L"Startup: enabled, command=%s", command.c_str());
    return true;
}

void OpenConfigFile() {
    if (g_configPath.empty()) {
        g_configPath = (GetExeDir() / L"config.ini").wstring();
    }
    HINSTANCE result = ShellExecuteW(
        nullptr, L"open", g_configPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        const std::wstring arguments = L"\"" + g_configPath + L"\"";
        ShellExecuteW(
            nullptr, L"open", L"notepad.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

struct EffectiveSettings {
    bool enabled = false;
    std::wstring videoPath;
    bool cover = true;
    bool pauseOnBattery = true;
    bool pauseOnFullscreen = true;
    bool pauseOnCovered = true;
    bool hasProfile = false;
};

const MonitorProfile* BestProfileForMonitor(
    const MonitorChoice& target,
    const std::vector<MonitorChoice>& monitors) {
    const MonitorProfile* best = nullptr;
    for (const auto& profile : g_profiles) {
        MonitorChoice resolved;
        if (!FindMonitorByKey(profile.monitorKey, monitors, resolved)) {
            continue;
        }
        if (resolved.index != target.index) {
            continue;
        }
        if (!best || profile.priority > best->priority) {
            best = &profile;
        }
    }
    return best;
}

// Enablement belongs to the physical monitor, so only [monitor:hw-...] sections
// may turn a display on or off. primary/index/DISPLAYn sections are content
// defaults and must never enable hardware that happens to match them.
const MonitorProfile* HardwareProfileForMonitor(
    const MonitorChoice& target,
    const std::vector<MonitorChoice>& monitors) {
    const MonitorProfile* best = nullptr;
    for (const auto& profile : g_profiles) {
        if (!IsHardwareMonitorKey(profile.monitorKey)) {
            continue;
        }
        MonitorChoice resolved;
        if (!FindMonitorByKey(profile.monitorKey, monitors, resolved)) {
            continue;
        }
        if (resolved.index != target.index) {
            continue;
        }
        if (!best || profile.priority > best->priority) {
            best = &profile;
        }
    }
    return best;
}

struct ResolvedMonitorProfile {
    const MonitorProfile* content = nullptr;  // video / fill / pause source
    const MonitorProfile* hardware = nullptr; // [monitor:hw-...] section, if any
    bool enabled = false;
};

ResolvedMonitorProfile ResolveMonitorProfile(
    const MonitorChoice& target,
    const std::vector<MonitorChoice>& monitors) {
    ResolvedMonitorProfile resolved;
    resolved.content = BestProfileForMonitor(target, monitors);
    if (!resolved.content) {
        resolved.content = &g_fallbackProfile;
    }
    resolved.hardware = HardwareProfileForMonitor(target, monitors);
    if (resolved.hardware) {
        resolved.enabled = resolved.hardware->enabled;
    } else {
        // Only an explicit command-line override is allowed to display on hardware
        // without a hw section. Everything else is unknown and stays off.
        resolved.enabled =
            resolved.content->sectionName == L"command-line" && resolved.content->enabled;
    }
    return resolved;
}

EffectiveSettings GetEffectiveSettings(
    const MonitorChoice& target,
    const std::vector<MonitorChoice>& monitors) {
    EffectiveSettings settings;
    settings.pauseOnBattery = g_options.pauseOnBattery;
    settings.pauseOnFullscreen = g_options.pauseOnFullscreen;
    settings.pauseOnCovered = g_options.pauseOnCovered;
    const ResolvedMonitorProfile resolved = ResolveMonitorProfile(target, monitors);
    const MonitorProfile& content = *resolved.content;
    settings.hasProfile = content.sectionName != L"default";
    settings.enabled = resolved.enabled;
    settings.videoPath = content.videoPath;
    settings.cover = content.cover;
    settings.pauseOnBattery = content.pauseOnBattery;
    settings.pauseOnFullscreen = content.pauseOnFullscreen;
    settings.pauseOnCovered = content.pauseOnCovered;
    return settings;
}

std::wstring PickVideoFile() {
    wchar_t buffer[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = g_controller;
    dialog.lpstrFilter =
        L"视频文件\0*.mp4;*.m4v;*.mov;*.mkv;*.wmv\0所有文件\0*.*\0\0";
    dialog.lpstrFile = buffer;
    dialog.nMaxFile = static_cast<DWORD>(_countof(buffer));
    dialog.lpstrTitle = L"选择壁纸视频";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                   OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&dialog)) {
        return {};
    }
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(buffer, ec);
    if (ec) {
        return buffer;
    }
    return absolute.lexically_normal().wstring();
}

struct VideoProbeResult {
    bool readable = false;
    bool h264 = false;
    bool av1 = false;
    bool compatible = false;
    HRESULT hr = S_OK;
    GUID subtype = GUID_NULL;
    UINT32 profile = 0;
    UINT32 width = 0;
    UINT32 height = 0;
    UINT32 fpsNum = 0;
    UINT32 fpsDen = 0;
    std::wstring error;
};

std::wstring VideoCodecName(GUID subtype) {
    if (subtype == MFVideoFormat_H264 || subtype == MFVideoFormat_H264_ES) {
        return L"H.264";
    }
    if (subtype == MFVideoFormat_HEVC || subtype == MFVideoFormat_HEVC_ES) {
        return L"HEVC";
    }
    if (subtype == MFVideoFormat_AV1) {
        return L"AV1";
    }
    if (subtype == MFVideoFormat_VP90) {
        return L"VP9";
    }
    if (subtype == MFVideoFormat_VP80) {
        return L"VP8";
    }
    if (subtype == MFVideoFormat_MPEG2) {
        return L"MPEG-2";
    }
    if (subtype == MFVideoFormat_WMV3) {
        return L"WMV3";
    }
    if (subtype == MFVideoFormat_WVC1) {
        return L"VC-1";
    }
    return L"其他编码";
}

std::wstring H264ProfileName(UINT32 profile) {
    switch (profile) {
    case eAVEncH264VProfile_Base:
        return L"Base/Simple";
    case eAVEncH264VProfile_Main:
        return L"Main";
    case eAVEncH264VProfile_Extended:
        return L"Extended";
    case eAVEncH264VProfile_High:
        return L"High";
    case eAVEncH264VProfile_High10:
        return L"High 10";
    case eAVEncH264VProfile_422:
        return L"High 4:2:2";
    case eAVEncH264VProfile_444:
        return L"High 4:4:4";
    case eAVEncH264VProfile_unknown:
        return L"profile 未知";
    default:
        return L"profile " + std::to_wstring(profile);
    }
}

bool IsH264ProfileCompatible(UINT32 profile) {
    return profile != eAVEncH264VProfile_High10 &&
           profile != eAVEncH264VProfile_422 &&
           profile != eAVEncH264VProfile_444;
}

// AV1 is not part of the guaranteed Windows H.264 path. Accept it only when the installed
// Media Foundation decoder can actually produce the D3D11-backed NV12 frames that
// VideoPipeline reads. Without this check, machines lacking a usable AV1 decoder would skip
// the auto-convert fallback and fail only when the scene is initialized.
bool CanDecodeAv1ToD3D11(const std::wstring& path) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels,
        2,
        D3D11_SDK_VERSION,
        device.GetAddressOf(),
        &level,
        context.GetAddressOf());
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: D3D11CreateDevice failed: %s", HrToString(hr).c_str());
        return false;
    }

    UINT resetToken = 0;
    ComPtr<IMFDXGIDeviceManager> deviceManager;
    hr = MFCreateDXGIDeviceManager(&resetToken, deviceManager.GetAddressOf());
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: MFCreateDXGIDeviceManager failed: %s", HrToString(hr).c_str());
        return false;
    }
    hr = deviceManager->ResetDevice(device.Get(), resetToken);
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: ResetDevice failed: %s", HrToString(hr).c_str());
        return false;
    }

    ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(attributes.GetAddressOf(), 3);
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: MFCreateAttributes failed: %s", HrToString(hr).c_str());
        return false;
    }
    attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, deviceManager.Get());
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, FALSE);

    ComPtr<IMFSourceReader> reader;
    hr = MFCreateSourceReaderFromURL(
        path.c_str(), attributes.Get(), reader.GetAddressOf());
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: source reader failed: %s", HrToString(hr).c_str());
        return false;
    }
    hr = reader->SetStreamSelection(
        static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: stream select (all off) failed: %s",
             HrToString(hr).c_str());
        return false;
    }
    hr = reader->SetStreamSelection(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: stream select (video on) failed: %s",
             HrToString(hr).c_str());
        return false;
    }

    ComPtr<IMFMediaType> outputType;
    hr = MFCreateMediaType(outputType.GetAddressOf());
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: MFCreateMediaType failed: %s", HrToString(hr).c_str());
        return false;
    }
    outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    hr = reader->SetCurrentMediaType(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outputType.Get());
    if (FAILED(hr)) {
        Logf(L"AV1 decode probe: NV12 output unavailable: %s", HrToString(hr).c_str());
        return false;
    }

    int dxgiFrames = 0;
    for (int attempt = 0; attempt < 60 && dxgiFrames < 3; ++attempt) {
        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
            0,
            &streamIndex,
            &flags,
            &timestamp,
            sample.GetAddressOf());
        if (FAILED(hr)) {
            Logf(L"AV1 decode probe: ReadSample failed: %s", HrToString(hr).c_str());
            return false;
        }
        if (flags & MF_SOURCE_READERF_ERROR) {
            Logf(L"AV1 decode probe: ReadSample reported ERROR");
            return false;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            break;
        }
        if (!sample) {
            continue;
        }
        ComPtr<IMFMediaBuffer> buffer;
        hr = sample->GetBufferByIndex(0, buffer.GetAddressOf());
        if (FAILED(hr)) {
            Logf(L"AV1 decode probe: sample has no buffer: %s", HrToString(hr).c_str());
            return false;
        }
        ComPtr<IMFDXGIBuffer> dxgiBuffer;
        if (FAILED(buffer.As(&dxgiBuffer))) {
            Logf(L"AV1 decode probe: decoder returned a CPU buffer, not D3D11 NV12");
            return false;
        }
        ComPtr<ID3D11Texture2D> texture;
        hr = dxgiBuffer->GetResource(IID_PPV_ARGS(texture.GetAddressOf()));
        if (FAILED(hr)) {
            Logf(L"AV1 decode probe: IMFDXGIBuffer::GetResource failed: %s",
                 HrToString(hr).c_str());
            return false;
        }
        ++dxgiFrames;
    }
    if (dxgiFrames < 3) {
        Logf(L"AV1 decode probe: only %d D3D11 frame(s) read", dxgiFrames);
        return false;
    }
    Logf(L"AV1 decode probe: D3D11 NV12 OK (%d frames)", dxgiFrames);
    return true;
}

VideoProbeResult ProbeVideoFile(const std::wstring& path) {
    VideoProbeResult result;
    ComPtr<IMFSourceReader> reader;
    HRESULT hr =
        MFCreateSourceReaderFromURL(path.c_str(), nullptr, reader.GetAddressOf());
    if (FAILED(hr)) {
        result.hr = hr;
        result.error = L"无法打开文件";
        Logf(L"Video probe: open failed (%s), hr=%s",
             path.c_str(), HrToString(hr).c_str());
        return result;
    }

    reader->SetStreamSelection(
        static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);

    ComPtr<IMFMediaType> type;
    hr = reader->GetNativeMediaType(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
        0,
        type.GetAddressOf());
    if (FAILED(hr)) {
        result.hr = hr;
        result.error = L"文件中没有可用的视频流";
        Logf(L"Video probe: no native video type (%s), hr=%s",
             path.c_str(), HrToString(hr).c_str());
        return result;
    }

    GUID major = GUID_NULL;
    type->GetGUID(MF_MT_MAJOR_TYPE, &major);
    type->GetGUID(MF_MT_SUBTYPE, &result.subtype);
    MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &result.width, &result.height);
    MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &result.fpsNum, &result.fpsDen);
    type->GetUINT32(MF_MT_MPEG2_PROFILE, &result.profile);

    result.readable = (major == MFMediaType_Video);
    if (!result.readable) {
        result.hr = E_FAIL;
        result.error = L"首选流不是视频";
        Logf(L"Video probe: first stream is not video (%s)", path.c_str());
        return result;
    }

    result.h264 = result.subtype == MFVideoFormat_H264 ||
                  result.subtype == MFVideoFormat_H264_ES;
    result.av1 = result.subtype == MFVideoFormat_AV1;
    if (result.h264) {
        result.compatible = IsH264ProfileCompatible(result.profile);
    } else if (result.av1) {
        result.compatible = CanDecodeAv1ToD3D11(path);
    }

    Logf(
        L"Video probe: codec=%s profile=%u size=%ux%u fps=%u/%u av1=%d compatible=%d",
        VideoCodecName(result.subtype).c_str(),
        result.profile,
        result.width,
        result.height,
        result.fpsNum,
        result.fpsDen,
        result.av1 ? 1 : 0,
        result.compatible ? 1 : 0);
    return result;
}

std::wstring BuildVideoIssueMessage(const std::wstring& path, const VideoProbeResult& probe) {
    if (!probe.readable) {
        std::wstring message = L"无法读取视频信息：";
        message += probe.error.empty() ? L"未知错误" : probe.error;
        if (FAILED(probe.hr)) {
            message += L"\n" + HrToString(probe.hr);
        }
        message += L"\n\n文件可能不是视频、已损坏，或缺少对应解码器。";
        return message;
    }

    std::wstring codec = VideoCodecName(probe.subtype);
    if (probe.h264) {
        codec += L" " + H264ProfileName(probe.profile);
    }
    std::wstring message = L"文件：" + std::filesystem::path(path).filename().wstring() + L"\n";
    message += L"编码：" + codec;
    if (probe.width > 0 && probe.height > 0) {
        message += L"，" + std::to_wstring(probe.width) + L"×" +
                   std::to_wstring(probe.height);
    }
    if (probe.fpsNum > 0 && probe.fpsDen > 0) {
        message += L" @ " + std::to_wstring(probe.fpsNum) + L"/" +
                   std::to_wstring(probe.fpsDen) + L" fps";
    }
    message += L"\n\n";
    if (probe.h264 && !probe.compatible) {
        message +=
            L"这是 H.264，但不是推荐的 8-bit 4:2:0（High 10 / 4:2:2 / 4:4:4）。"
            L"\n当前管线只请求 NV12 输出，可能无法正确播放或会降级。";
    } else if (probe.av1 && !probe.compatible) {
        message +=
            L"这是 AV1，但本机的 Media Foundation 解码器无法输出 D3D11 NV12 帧。"
            L"\n可能缺少或禁用了 AV1 解码器 / 硬件解码；可以安装更新 AV1 视频扩展。";
    } else {
        message +=
            L"这不是 H.264。能否播放取决于系统解码器和扩展（HEVC/AV1 等），"
            L"\n可能无法播放。";
    }
    message += L"\n\n推荐：H.264 High，8-bit 4:2:0（yuv420p），CFR，无音轨。";
    return message;
}

bool ConfirmVideoConvert(const std::wstring& path, const VideoProbeResult& probe) {
    std::wstring message = BuildVideoIssueMessage(path, probe);
    if (!probe.readable) {
        message +=
            L"\n\n可以尝试用 ffmpeg 重新解码并转换为兼容格式；"
            L"\n如果文件不是视频或已损坏，转换会失败。";
    } else {
        message += L"\n\n将用本机 ffmpeg 自动转换为兼容格式（H.264），可能需要一点时间。";
    }
    message +=
        L"\n\n是否自动转换后使用？"
        L"\n  是(Y)：转换并应用（原文件不会被修改）"
        L"\n  否(N)：取消，不更改当前壁纸";

    return MessageBoxW(
               g_controller,
               message.c_str(),
               L"视频兼容性提示",
               MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON1) == IDYES;
}

enum class Av1PlaybackChoice {
    Direct,
    Convert,
    Cancel,
};

Av1PlaybackChoice AskAv1PlaybackChoice(const std::wstring& path, const VideoProbeResult& probe) {
    std::wstring message =
        L"检测到本机可解码的 AV1 视频：\n" +
        std::filesystem::path(path).filename().wstring();
    if (probe.width > 0 && probe.height > 0) {
        message += L"\n" + std::to_wstring(probe.width) + L"×" +
                   std::to_wstring(probe.height);
        if (probe.fpsNum > 0 && probe.fpsDen > 0) {
            message += L" @ " + std::to_wstring(probe.fpsNum) + L"/" +
                       std::to_wstring(probe.fpsDen) + L" fps";
        }
    }
    message +=
        L"\n\n直接使用（是/Y）：立即播放原文件，不生成大文件；GPU 解码 / 视频处理负载较高。"
        L"\n转换后使用（否/N）：先转为 H.264 30fps 再播放，省 GPU 视频引擎负载，但转换耗时且占磁盘。"
        L"\n取消：不更改当前壁纸。";
    const int choice = MessageBoxW(
        g_controller,
        message.c_str(),
        L"AV1 视频：直接使用还是转换？",
        MB_ICONQUESTION | MB_YESNOCANCEL | MB_DEFBUTTON1);
    if (choice == IDYES) {
        return Av1PlaybackChoice::Direct;
    }
    if (choice == IDNO) {
        return Av1PlaybackChoice::Convert;
    }
    return Av1PlaybackChoice::Cancel;
}

void ShowFfmpegMissing(const std::wstring& path, const VideoProbeResult& probe) {
    std::wstring message;
    if (probe.compatible) {
        message =
            L"未检测到 ffmpeg，无法把这段 AV1 转成 H.264。"
            L"\n可以重新选择该文件并在提示里选“是/Y”直接使用原文件，"
            L"\n或安装 ffmpeg 并加入 PATH（或把 ffmpeg.exe 放到程序目录）后再选“否/N”。"
            L"\n当前壁纸保持不变。";
    } else {
        message = BuildVideoIssueMessage(path, probe);
        message +=
            L"\n\n未检测到 ffmpeg，无法自动转换。"
            L"\n请安装 ffmpeg 并加入 PATH（或把 ffmpeg.exe 放到程序目录），"
            L"\n也可以先运行 tools\\prepare-media.ps1 转换后再选择。"
            L"\n当前壁纸保持不变。";
    }
    MessageBoxW(g_controller, message.c_str(), L"视频兼容性提示", MB_ICONERROR | MB_OK);
}

void ShowConversionFailure(const std::wstring& error) {
    std::wstring message = L"自动转换失败，未更改当前壁纸。";
    if (!error.empty()) {
        message += L"\n\n";
        message += error;
    }
    message += L"\n\n也可以手动运行 tools\\prepare-media.ps1 转换后再选择。\n详情见 wallpaper.log。";
    MessageBoxW(g_controller, message.c_str(), kWindowTitle, MB_ICONERROR | MB_OK);
}

VideoConversionRequest MakeConversionRequest(
    const std::wstring& path,
    const VideoProbeResult& probe) {
    VideoConversionRequest request;
    request.sourcePath = path;
    request.width = probe.width;
    request.height = probe.height;
    request.fpsNum = probe.fpsNum;
    request.fpsDen = probe.fpsDen;
    return request;
}

void SaveHardwareSettings(const MonitorChoice& monitor, const EffectiveSettings& settings) {
    if (monitor.hardwareKey.empty()) {
        Logf(L"Settings: %s has no hardware key", MonitorLabel(monitor).c_str());
        return;
    }
    const std::wstring section = L"monitor:" + monitor.hardwareKey;
    auto write = [&](const wchar_t* key, const std::wstring& value) {
        if (!WritePrivateProfileStringW(
                section.c_str(), key, value.c_str(), g_configPath.c_str())) {
            Logf(L"Settings: WritePrivateProfileStringW(%s) failed, GetLastError=%lu",
                 key, GetLastError());
        }
    };
    write(L"video", settings.videoPath);
    write(L"fill", settings.cover ? L"cover" : L"contain");
    write(L"enabled", settings.enabled ? L"1" : L"0");
    write(L"pause_on_battery", settings.pauseOnBattery ? L"1" : L"0");
    write(L"pause_on_fullscreen", settings.pauseOnFullscreen ? L"1" : L"0");
    write(L"pause_on_covered", settings.pauseOnCovered ? L"1" : L"0");
    Logf(
        L"Settings: wrote %s enabled=%d fill=%s video=%s",
        section.c_str(),
        settings.enabled ? 1 : 0,
        settings.cover ? L"cover" : L"contain",
        settings.videoPath.c_str());
    g_reloadRequested = true;
    g_forceReinit = true;
    g_lastEnvCheck = 0;
}

bool HandleMonitorMenuCommand(UINT id) {
    enum class Action { None, Enable, Video, Cover, Contain };
    Action action = Action::None;
    UINT base = 0;
    if (id >= kMonMenuEnableBase && id < kMonMenuEnableBase + kMonMenuItemSpan) {
        action = Action::Enable;
        base = kMonMenuEnableBase;
    } else if (id >= kMonMenuVideoBase && id < kMonMenuVideoBase + kMonMenuItemSpan) {
        action = Action::Video;
        base = kMonMenuVideoBase;
    } else if (id >= kMonMenuCoverBase && id < kMonMenuCoverBase + kMonMenuItemSpan) {
        action = Action::Cover;
        base = kMonMenuCoverBase;
    } else if (id >= kMonMenuContainBase && id < kMonMenuContainBase + kMonMenuItemSpan) {
        action = Action::Contain;
        base = kMonMenuContainBase;
    } else {
        return false;
    }

    const int index = static_cast<int>(id - base);
    std::vector<MonitorChoice> monitors;
    if (!CollectMonitors(monitors)) {
        return true;
    }
    const auto monitorIt = std::find_if(
        monitors.begin(), monitors.end(), [&](const MonitorChoice& monitor) {
            return monitor.index == index;
        });
    if (monitorIt == monitors.end()) {
        Logf(L"Settings: monitor %d is no longer connected", index);
        return true;
    }

    const MonitorChoice monitor = *monitorIt;
    EffectiveSettings settings = GetEffectiveSettings(monitor, monitors);
    switch (action) {
    case Action::Enable:
        settings.enabled = !settings.enabled;
        if (settings.enabled && settings.videoPath.empty()) {
            settings.videoPath = g_defaultVideoPath;
        }
        break;
    case Action::Video: {
        std::wstring videoPath = PickVideoFile();
        if (videoPath.empty()) {
            return true;
        }
        const VideoProbeResult probe = ProbeVideoFile(videoPath);

        auto convertAndUse = [&]() -> bool {
            std::wstring convertedPath;
            std::wstring convertError;
            ScopedFlag converting(g_convertingVideo);
            const VideoConversionResult result = ConvertVideoToCompatible(
                MakeConversionRequest(videoPath, probe),
                [](const std::wstring& path) { return ProbeVideoFile(path).compatible; },
                convertedPath,
                convertError);
            if (result == VideoConversionResult::Cancelled) {
                Logf(L"Settings: user cancelled video conversion: %s",
                     videoPath.c_str());
                return false;
            }
            if (result != VideoConversionResult::Success) {
                Logf(L"Settings: video conversion failed for %s: %s",
                     videoPath.c_str(),
                     convertError.c_str());
                ShowConversionFailure(convertError);
                return false;
            }
            const VideoProbeResult convertedProbe = ProbeVideoFile(convertedPath);
            if (!convertedProbe.compatible) {
                Logf(L"Settings: converted video is still incompatible: %s",
                     convertedPath.c_str());
                ShowConversionFailure(L"转换后的文件仍不是兼容的 H.264 8-bit 4:2:0 视频。");
                return false;
            }
            Logf(L"Settings: using converted video: %s", convertedPath.c_str());
            videoPath = convertedPath;
            return true;
        };

        if (!probe.compatible) {
            if (FindFfmpeg().empty()) {
                Logf(L"Settings: incompatible video and ffmpeg not found: %s",
                     videoPath.c_str());
                ShowFfmpegMissing(videoPath, probe);
                return true;
            }
            if (!ConfirmVideoConvert(videoPath, probe)) {
                Logf(L"Settings: user cancelled incompatible video: %s",
                    videoPath.c_str());
                return true;
            }
            if (!convertAndUse()) {
                return true;
            }
        } else if (probe.av1) {
            const Av1PlaybackChoice choice = AskAv1PlaybackChoice(videoPath, probe);
            if (choice == Av1PlaybackChoice::Direct) {
                Logf(L"Settings: using AV1 directly: %s", videoPath.c_str());
            } else if (choice == Av1PlaybackChoice::Convert) {
                if (FindFfmpeg().empty()) {
                    Logf(L"Settings: AV1 conversion requested but ffmpeg not found: %s",
                         videoPath.c_str());
                    ShowFfmpegMissing(videoPath, probe);
                    return true;
                }
                if (!convertAndUse()) {
                    return true;
                }
            } else {
                Logf(L"Settings: user cancelled AV1 choice: %s", videoPath.c_str());
                return true;
            }
        }
        settings.videoPath = videoPath;
        settings.enabled = true;
        break;
    }
    case Action::Cover:
        settings.cover = true;
        break;
    case Action::Contain:
        settings.cover = false;
        break;
    default:
        return true;
    }
    SaveHardwareSettings(monitor, settings);
    return true;
}

void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    const std::wstring versionLine =
        L"Video Wallpaper " + std::wstring(VIDEO_WALLPAPER_VERSION);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, versionLine.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuPause, g_userPaused ? L"继续播放" : L"暂停播放");
    AppendMenuW(menu, MF_STRING, kMenuReload, L"重新加载配置");

    // Each monitor is a direct submenu of the tray menu. The old "显示器设置" wrapper
    // added an extra level without grouping anything else, so it was removed.
    std::vector<MonitorChoice> monitors;
    if (CollectMonitors(monitors)) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        for (const auto& monitor : monitors) {
            const int width = monitor.monitor.right - monitor.monitor.left;
            const int height = monitor.monitor.bottom - monitor.monitor.top;
            std::wstring shortDevice = monitor.device;
            if (shortDevice.rfind(L"\\\\.\\", 0) == 0) {
                shortDevice = shortDevice.substr(4);
            }

            const EffectiveSettings settings =
                GetEffectiveSettings(monitor, monitors);
            const std::wstring info = L"当前视频: " +
                (settings.videoPath.empty()
                     ? L"未配置"
                     : std::filesystem::path(settings.videoPath).filename().wstring());

            HMENU submenu = CreatePopupMenu();
            if (!submenu) {
                continue;
            }
            AppendMenuW(submenu, MF_STRING | MF_GRAYED, 0, info.c_str());
            AppendMenuW(
                submenu,
                MF_STRING,
                kMonMenuEnableBase + monitor.index,
                settings.enabled ? L"停用此显示器" : L"启用此显示器");
            AppendMenuW(
                submenu,
                MF_STRING,
                kMonMenuVideoBase + monitor.index,
                L"选择视频...");
            AppendMenuW(submenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(
                submenu,
                MF_STRING | (settings.cover ? MF_CHECKED : 0),
                kMonMenuCoverBase + monitor.index,
                L"裁切填满 (cover)");
            AppendMenuW(
                submenu,
                MF_STRING | (!settings.cover ? MF_CHECKED : 0),
                kMonMenuContainBase + monitor.index,
                L"保留黑边 (contain)");

            std::wstring label = std::to_wstring(monitor.index) + L": " +
                                 std::to_wstring(width) + L"×" +
                                 std::to_wstring(height) + L" · " + shortDevice;
            if (monitor.primary) {
                label += L" primary";
            }
            if (!monitor.hardwareName.empty()) {
                label += L" · " + monitor.hardwareName;
            }
            label += settings.enabled ? L" · 已启用" : L" · 已停用";
            AppendMenuW(
                menu,
                MF_POPUP,
                reinterpret_cast<UINT_PTR>(submenu),
                label.c_str());
        }
    } else {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"未检测到显示器");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuOpenConfig, L"编辑配置文件");
    AppendMenuW(
        menu,
        MF_STRING | (IsStartupEnabled() ? MF_CHECKED : 0),
        kMenuStartup,
        L"开机启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExit, L"退出");
    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(g_controller);
    TrackPopupMenu(
        menu,
        TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
        point.x,
        point.y,
        0,
        g_controller,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(g_controller, WM_NULL, 0, 0);
}

void UpdateTrayTip(const wchar_t* state) {
    if (!g_trayAdded || !g_controller) {
        return;
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g_controller;
    data.uID = kTrayIconId;
    data.uFlags = NIF_TIP;
    swprintf_s(
        data.szTip,
        L"Video Wallpaper %s - %s",
        VIDEO_WALLPAPER_VERSION,
        state ? state : L"playing");
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void AddTrayIcon() {
    if (!g_controller) {
        return;
    }
    if (!g_trayIcon) {
        g_trayIcon = LoadAppIcon(GetModuleHandleW(nullptr));
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g_controller;
    data.uID = kTrayIconId;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = kMsgTray;
    data.hIcon = g_trayIcon;
    swprintf_s(data.szTip, L"Video Wallpaper %s", VIDEO_WALLPAPER_VERSION);
    if (Shell_NotifyIconW(NIM_ADD, &data)) {
        g_trayAdded = true;
    } else {
        g_trayAdded = false;
        Logf(L"Shell_NotifyIcon(NIM_ADD) failed, GetLastError=%lu", GetLastError());
    }
}

void RemoveTrayIcon() {
    if (!g_trayAdded || !g_controller) {
        return;
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g_controller;
    data.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &data);
    g_trayAdded = false;
}

void ToggleUserPause() {
    g_userPaused = !g_userPaused;
    g_lastEnvCheck = 0; // apply immediately on the next loop iteration
    Logf(L"User pause=%d", g_userPaused ? 1 : 0);
    UpdateTrayTip(g_userPaused ? L"paused by user" : L"playing");
}

void UpdateEnvironmentState() {
    SYSTEM_POWER_STATUS powerStatus{};
    const bool batteryActive = [&]() {
        if (!GetSystemPowerStatus(&powerStatus)) {
            return false;
        }
        const bool onBattery = powerStatus.ACLineStatus == 0;
        const bool batterySaver = (powerStatus.SystemStatusFlag & 1) != 0;
        return onBattery || batterySaver;
    }();

    bool fullscreenActive = false;
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        fullscreenActive = state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_BUSY;
    }

    g_batteryActive = batteryActive;
    g_fullscreenActive = fullscreenActive;

    for (auto& instancePtr : g_instances) {
        auto& instance = *instancePtr;
        const bool covered = IsMonitorCovered(instance.monitor.work);
        const bool paused =
            g_userPaused || g_locked || g_displayOff || g_suspended ||
            (g_batteryActive && instance.profile.pauseOnBattery) ||
            (g_fullscreenActive && instance.profile.pauseOnFullscreen) ||
            (covered && instance.profile.pauseOnCovered);
        if (paused != instance.paused) {
            instance.paused = paused;
            instance.pacingReset = true;
            instance.hasNextDue = false;
            Logf(
                L"%s policy pause=%d (locked=%d displayOff=%d suspended=%d battery=%d fullscreen=%d covered=%d user=%d)",
                InstanceLabel(instance).c_str(),
                paused ? 1 : 0,
                g_locked ? 1 : 0,
                g_displayOff ? 1 : 0,
                g_suspended ? 1 : 0,
                g_batteryActive ? 1 : 0,
                g_fullscreenActive ? 1 : 0,
                covered ? 1 : 0,
                g_userPaused ? 1 : 0);
        }
    }
}

LRESULT CALLBACK RenderWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_DESTROY:
        Logf(L"Render window destroyed, hwnd=%p", hwnd);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

LRESULT CALLBACK ControllerWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    // The progress dialog pumps messages while ffmpeg runs. Ignore new tray commands so a
    // second selection cannot start while the first conversion is still in progress.
    if (g_convertingVideo &&
        (message == kMsgTray || message == WM_COMMAND || message == WM_HOTKEY)) {
        return 0;
    }
    switch (message) {
    case kMsgTray:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
            ShowTrayMenu();
        } else if (lParam == WM_LBUTTONDBLCLK) {
            ToggleUserPause();
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kMenuPause:
            ToggleUserPause();
            return 0;
        case kMenuReload:
            Logf(L"Reload requested from tray");
            g_reloadRequested = true;
            g_forceReinit = true;
            return 0;
        case kMenuOpenConfig:
            OpenConfigFile();
            return 0;
        case kMenuStartup: {
            const bool current = IsStartupEnabled();
            if (SetStartupEnabled(!current)) {
                // Nothing else to do; the menu is rebuilt on every open.
            }
            return 0;
        }
        case kMenuExit:
            Logf(L"Exit requested from tray");
            g_quit = true;
            PostQuitMessage(0);
            return 0;
        default:
            if (HandleMonitorMenuCommand(LOWORD(wParam))) {
                return 0;
            }
            break;
        }
        break;
    case WM_HOTKEY:
        if (wParam == kHotkeyPause) {
            ToggleUserPause();
            return 0;
        }
        if (wParam == kHotkeyQuit) {
            Logf(L"Exit requested from hotkey");
            g_quit = true;
            PostQuitMessage(0);
            return 0;
        }
        break;
    case WM_WTSSESSION_CHANGE:
        if (wParam == WTS_SESSION_LOCK || wParam == WTS_SESSION_LOGOFF) {
            g_locked = true;
            g_lastEnvCheck = 0;
            Logf(L"Session locked/logoff");
        } else if (wParam == WTS_SESSION_UNLOCK) {
            g_locked = false;
            g_forceReinit = true;
            g_lastEnvCheck = 0;
            Logf(L"Session unlocked; scheduling layer re-check");
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMSUSPEND) {
            g_suspended = true;
            g_lastEnvCheck = 0;
            Logf(L"System suspend");
        } else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
            g_suspended = false;
            g_lastEnvCheck = 0;
            Logf(L"System resume");
        } else if (wParam == PBT_POWERSETTINGCHANGE && lParam) {
            const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lParam);
            if (setting->PowerSetting == kConsoleDisplayStateGuid &&
                setting->DataLength >= sizeof(DWORD)) {
                const DWORD state = *reinterpret_cast<const DWORD*>(setting->Data);
                g_displayOff = state == 0;
                g_lastEnvCheck = 0;
                Logf(L"Console display state=%lu", state);
            }
        }
        return TRUE;
    case WM_DISPLAYCHANGE:
        Logf(L"Display change; scheduling scene recreation");
        g_forceReinit = true;
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam) {
            g_quit = true;
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_CLOSE:
        return 0;
    default:
        if (message == g_msgTaskbarCreated && g_msgTaskbarCreated != 0) {
            Logf(L"TaskbarCreated; explorer restarted");
            g_trayAdded = false;
            AddTrayIcon();
            g_forceReinit = true;
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool RegisterWindowClasses(HINSTANCE instance) {
    const HICON appIcon = LoadAppIcon(instance);

    WNDCLASSEXW controller{};
    controller.cbSize = sizeof(controller);
    controller.lpfnWndProc = ControllerWndProc;
    controller.hInstance = instance;
    controller.lpszClassName = kControllerClass;
    controller.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    controller.hIcon = appIcon;
    controller.hIconSm = appIcon;
    if (!RegisterClassExW(&controller) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Logf(L"RegisterClassExW(controller) failed, GetLastError=%lu", GetLastError());
        return false;
    }

    WNDCLASSEXW render{};
    render.cbSize = sizeof(render);
    render.lpfnWndProc = RenderWndProc;
    render.hInstance = instance;
    render.lpszClassName = kRenderClass;
    render.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    render.hIcon = appIcon;
    render.hIconSm = appIcon;
    if (!RegisterClassExW(&render) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Logf(L"RegisterClassExW(render) failed, GetLastError=%lu", GetLastError());
        return false;
    }
    return true;
}

void DestroyScenes() {
    for (auto& instance : g_instances) {
        if (instance->pipeline) {
            instance->pipeline->Shutdown();
            instance->pipeline.reset();
        }
        if (instance->render) {
            if (IsWindow(instance->render)) {
                DestroyWindow(instance->render);
            }
            instance->render = nullptr;
        }
    }
    g_instances.clear();
    g_layer = DesktopLayer{};
}

SceneStatus CreateScenes(HINSTANCE instance) {
    DestroyScenes();
    g_lastSceneError.clear();

    g_layer = ProbeDesktopLayer(true);
    if (!IsLayerValid(g_layer)) {
        g_lastSceneError = L"桌面层级不可用";
        Logf(L"Scene: desktop layer unavailable (progman=%p worker=%p defview=%p)",
             g_layer.progman, g_layer.workerW, g_layer.defView);
        return SceneStatus::Failed;
    }

    std::vector<MonitorChoice> monitors;
    if (!CollectMonitors(monitors)) {
        g_lastSceneError = L"无法枚举显示器";
        Logf(L"Scene: no monitors found");
        return SceneStatus::Failed;
    }
    for (const auto& monitor : monitors) {
        Logf(
            L"Monitor %d: %s primary=%d hw=%s name=%s rect=(%ld,%ld,%ld,%ld) work=(%ld,%ld,%ld,%ld)",
            monitor.index,
            monitor.device.c_str(),
            monitor.primary ? 1 : 0,
            monitor.hardwareKey.c_str(),
            monitor.hardwareName.c_str(),
            monitor.monitor.left,
            monitor.monitor.top,
            monitor.monitor.right,
            monitor.monitor.bottom,
            monitor.work.left,
            monitor.work.top,
            monitor.work.right,
            monitor.work.bottom);
    }

    struct Candidate {
        MonitorChoice monitor;
        const MonitorProfile* profile = nullptr;
    };
    std::vector<Candidate> candidates;
    for (const auto& monitor : monitors) {
        const ResolvedMonitorProfile resolved = ResolveMonitorProfile(monitor, monitors);
        if (!resolved.enabled) {
            if (!resolved.hardware) {
                if (resolved.content != &g_fallbackProfile) {
                    Logf(
                        L"Scene: %s has no hardware profile; disabled by default "
                        L"(enabled from profile %s is ignored)",
                        MonitorLabel(monitor).c_str(),
                        resolved.content->sectionName.c_str());
                } else {
                    Logf(L"Scene: %s has no hardware profile; disabled by default",
                         MonitorLabel(monitor).c_str());
                }
            } else {
                Logf(
                    L"Scene: %s disabled by profile %s",
                    MonitorLabel(monitor).c_str(),
                    resolved.hardware->sectionName.c_str());
            }
            continue;
        }
        candidates.push_back(Candidate{monitor, resolved.content});
    }

    if (candidates.empty()) {
        // Every display was disabled on purpose (tray menu or config). This is a valid
        // idle state, not a startup failure: show nothing and wait for the next config change.
        Logf(L"Scene: no display has wallpaper enabled; idling in tray");
        return SceneStatus::Idle;
    }

    for (const auto& candidate : candidates) {
        const MonitorProfile& profile = *candidate.profile;
        const MonitorChoice& monitor = candidate.monitor;
        if (profile.videoPath.empty()) {
            Logf(L"Scene: profile %s has no video path", profile.sectionName.c_str());
            g_lastSceneError = L"显示器配置没有视频文件: " + profile.sectionName;
            continue;
        }
        if (!std::filesystem::exists(std::filesystem::path(profile.videoPath))) {
            Logf(L"Scene: profile %s video missing: %s", profile.sectionName.c_str(),
                 profile.videoPath.c_str());
            g_lastSceneError = L"找不到视频文件: " + profile.videoPath;
            continue;
        }

        const int width = monitor.monitor.right - monitor.monitor.left;
        const int height = monitor.monitor.bottom - monitor.monitor.top;
        if (width <= 0 || height <= 0) {
            Logf(L"Scene: monitor %d has invalid rectangle", monitor.index);
            g_lastSceneError = L"显示器尺寸无效";
            continue;
        }

        auto monitorInstance = std::make_unique<MonitorInstance>();
        monitorInstance->profile = profile;
        monitorInstance->monitor = monitor;

        monitorInstance->render = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kRenderClass,
            kWindowTitle,
            WS_POPUP | WS_CLIPCHILDREN,
            monitor.monitor.left,
            monitor.monitor.top,
            width,
            height,
            nullptr,
            nullptr,
            instance,
            nullptr);
        if (!monitorInstance->render) {
            Logf(L"Scene: CreateWindowExW failed for %s, GetLastError=%lu",
                 MonitorLabel(monitor).c_str(), GetLastError());
            g_lastSceneError = L"创建窗口失败";
            continue;
        }

        if (!AttachToDesktopLayer(monitorInstance->render, monitor.monitor, g_layer)) {
            DestroyWindow(monitorInstance->render);
            monitorInstance->render = nullptr;
            g_lastSceneError = L"无法挂载到桌面层";
            continue;
        }

        monitorInstance->pipeline = std::make_unique<VideoPipeline>();
        if (!monitorInstance->pipeline->Initialize(
                monitorInstance->render, width, height, profile.videoPath, profile.cover)) {
            const std::wstring pipelineError = monitorInstance->pipeline->LastError();
            Logf(L"Scene: pipeline initialization failed for %s: %s",
                 MonitorLabel(monitor).c_str(), pipelineError.c_str());
            g_lastSceneError = L"无法解码视频 " +
                               std::filesystem::path(profile.videoPath).filename().wstring();
            if (!pipelineError.empty()) {
                g_lastSceneError += L"：" + pipelineError;
            }
            if (IsWindow(monitorInstance->render)) {
                DestroyWindow(monitorInstance->render);
            }
            monitorInstance->render = nullptr;
            continue;
        }

        monitorInstance->pacingReset = true;
        monitorInstance->hasNextDue = false;
        monitorInstance->paused = false;
        Logf(
            L"%s scene created: video=%s display=%dx%d",
            MonitorLabel(monitor).c_str(),
            profile.videoPath.c_str(),
            width,
            height);
        g_instances.push_back(std::move(monitorInstance));
    }

    if (g_instances.empty()) {
        if (g_lastSceneError.empty()) {
            g_lastSceneError = L"没有成功创建任何显示器画面（视频可能无法解码，详情见日志）";
        }
        Logf(L"Scene: no monitor scenes were created");
        return SceneStatus::Failed;
    }

    g_reinitFailures = 0;
    g_messageBoxShown = false;
    Logf(L"Scene: %zu monitor scene(s) created", g_instances.size());
    return SceneStatus::Active;
}

bool SceneStillValid() {
    if (g_instances.empty()) {
        return false;
    }
    if (!IsLayerValid(g_layer)) {
        return false;
    }
    const HWND expectedParent = g_layer.raised ? g_layer.progman : g_layer.workerW;

    for (const auto& instance : g_instances) {
        if (!instance->pipeline || !instance->render || !IsWindow(instance->render)) {
            return false;
        }
        if (GetParent(instance->render) != expectedParent) {
            return false;
        }
        if (!MonitorStillMatches(*instance)) {
            Logf(L"Monitor configuration changed for %s; rebuilding",
                 InstanceLabel(*instance).c_str());
            return false;
        }
    }

    if (g_layer.raised) {
        HWND currentDefView =
            FindWindowExW(g_layer.progman, nullptr, L"SHELLDLL_DefView", nullptr);
        if (!currentDefView || currentDefView != g_layer.defView) {
            return false;
        }
        HWND currentWorker = FindWindowExW(g_layer.progman, nullptr, L"WorkerW", nullptr);
        if (currentWorker) {
            g_layer.workerW = currentWorker;
        }
    }
    return true;
}

void RecreateScenes(HINSTANCE instance, bool fatalOnFailure, bool force = false) {
    const ULONGLONG now = GetTickCount64();
    if (!force && !fatalOnFailure && now - g_lastReinitAttempt < kReinitRetryIntervalMs) {
        return;
    }
    g_lastReinitAttempt = now;

    const SceneStatus status = CreateScenes(instance);
    if (status == SceneStatus::Active) {
        g_sceneIdle = false;
        g_lastEnvCheck = 0;
        return;
    }
    if (status == SceneStatus::Idle) {
        // User disabled every display. Keep the tray icon alive quietly instead of showing
        // "无法启动视频壁纸" and retrying the scene setup every 1.5 seconds.
        g_sceneIdle = true;
        g_reinitFailures = 0;
        g_messageBoxShown = false;
        g_lastEnvCheck = 0;
        return;
    }

    g_sceneIdle = false;
    ++g_reinitFailures;
    Logf(L"Scene recreation failed (attempt %d)", g_reinitFailures);
    if (fatalOnFailure || (!g_messageBoxShown && g_reinitFailures >= 3)) {
        g_messageBoxShown = true;
        std::wstring message = L"无法启动视频壁纸。\r\n\r\n";
        if (!g_lastSceneError.empty()) {
            message += L"错误: ";
            message += g_lastSceneError;
            message += L"\r\n";
        }
        message += L"详情见同目录 wallpaper.log。";
        MessageBoxW(nullptr, message.c_str(), kWindowTitle, MB_ICONERROR | MB_OK);
    }
}

void ShutdownApp() {
    DestroyScenes();
    if (g_controller) {
        RemoveTrayIcon();
        if (g_powerNotify) {
            UnregisterPowerSettingNotification(g_powerNotify);
            g_powerNotify = nullptr;
        }
        WTSUnRegisterSessionNotification(g_controller);
        UnregisterHotKey(g_controller, kHotkeyPause);
        UnregisterHotKey(g_controller, kHotkeyQuit);
        if (IsWindow(g_controller)) {
            DestroyWindow(g_controller);
        }
        g_controller = nullptr;
    }
    if (g_highResTimer) {
        CloseHandle(g_highResTimer);
        g_highResTimer = nullptr;
    }
    MFShutdown();
}

bool CreateController(HINSTANCE instance) {
    g_controller = CreateWindowExW(
        0,
        kControllerClass,
        kWindowTitle,
        WS_OVERLAPPED,
        0,
        0,
        0,
        0,
        nullptr,
        nullptr,
        instance,
        nullptr);
    if (!g_controller) {
        Logf(L"CreateWindowExW(controller) failed, GetLastError=%lu", GetLastError());
        return false;
    }

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    AddTrayIcon();
    if (!RegisterHotKey(g_controller, kHotkeyPause, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'P')) {
        Logf(L"RegisterHotKey(Ctrl+Alt+P) failed, GetLastError=%lu", GetLastError());
    }
    if (!RegisterHotKey(
            g_controller, kHotkeyQuit, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'Q')) {
        Logf(L"RegisterHotKey(Ctrl+Alt+Shift+Q) failed, GetLastError=%lu", GetLastError());
    }
    WTSRegisterSessionNotification(g_controller, NOTIFY_FOR_THIS_SESSION);
    g_powerNotify = RegisterPowerSettingNotification(
        g_controller, &kConsoleDisplayStateGuid, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!g_powerNotify) {
        Logf(L"RegisterPowerSettingNotification failed, GetLastError=%lu", GetLastError());
    }
    return true;
}

} // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // Per-monitor physical coordinates for the wallpaper windows and cover checks.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Diagnostic-only paths: inspect or convert a candidate file without opening the UI.
    {
        int diagArgc = 0;
        std::wstring probePath;
        std::wstring convertPath;
        if (LPWSTR* diagArgv = CommandLineToArgvW(GetCommandLineW(), &diagArgc)) {
            if (diagArgc >= 3) {
                if (EqualsIgnoreCase(diagArgv[1], L"--probe-video")) {
                    probePath = diagArgv[2];
                } else if (EqualsIgnoreCase(diagArgv[1], L"--convert-video")) {
                    convertPath = diagArgv[2];
                }
            }
            LocalFree(diagArgv);
        }
        if (!probePath.empty() || !convertPath.empty()) {
            LogInit();
            const HRESULT diagCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(diagCom)) {
                Logf(L"Diagnostic CLI: CoInitializeEx failed");
                return 1;
            }
            const HRESULT diagMf = MFStartup(MF_VERSION, MFSTARTUP_FULL);
            if (FAILED(diagMf)) {
                Logf(L"Diagnostic CLI: MFStartup failed");
                CoUninitialize();
                return 1;
            }
            int exitCode = 0;
            if (!probePath.empty()) {
                const VideoProbeResult probe = ProbeVideoFile(probePath);
                Logf(
                    L"Probe CLI result: path=%s readable=%d h264=%d av1=%d compatible=%d codec=%s profile=%u size=%ux%u fps=%u/%u",
                    probePath.c_str(),
                    probe.readable ? 1 : 0,
                    probe.h264 ? 1 : 0,
                    probe.av1 ? 1 : 0,
                    probe.compatible ? 1 : 0,
                    VideoCodecName(probe.subtype).c_str(),
                    probe.profile,
                    probe.width,
                    probe.height,
                    probe.fpsNum,
                    probe.fpsDen);
            } else {
                const VideoProbeResult probe = ProbeVideoFile(convertPath);
                std::wstring outputPath;
                std::wstring error;
                const VideoConversionResult result = ConvertVideoToCompatible(
                    MakeConversionRequest(convertPath, probe),
                    [](const std::wstring& path) { return ProbeVideoFile(path).compatible; },
                    outputPath,
                    error);
                if (result == VideoConversionResult::Success) {
                    const VideoProbeResult converted = ProbeVideoFile(outputPath);
                    Logf(
                        L"Convert CLI result: source=%s output=%s compatible=%d codec=%s profile=%u size=%ux%u fps=%u/%u",
                        convertPath.c_str(),
                        outputPath.c_str(),
                        converted.compatible ? 1 : 0,
                        VideoCodecName(converted.subtype).c_str(),
                        converted.profile,
                        converted.width,
                        converted.height,
                        converted.fpsNum,
                        converted.fpsDen);
                    exitCode = converted.compatible ? 0 : 1;
                } else {
                    Logf(
                        L"Convert CLI failed: source=%s cancelled=%d error=%s",
                        convertPath.c_str(),
                        result == VideoConversionResult::Cancelled ? 1 : 0,
                        error.c_str());
                    exitCode = 1;
                }
            }
            MFShutdown();
            CoUninitialize();
            return exitCode;
        }
    }

    HANDLE singleInstance = CreateMutexW(nullptr, TRUE, L"Local\\VideoWallpaper.SingleInstance");
    if (!singleInstance || GetLastError() == ERROR_ALREADY_EXISTS) {
        LogInit();
        Logf(L"Another Video Wallpaper instance is already running; exiting");
        return 0;
    }

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comHr)) {
        MessageBoxW(nullptr, L"CoInitializeEx failed.", kWindowTitle, MB_ICONERROR | MB_OK);
        return 1;
    }
    const HRESULT mfHr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(mfHr)) {
        MessageBoxW(nullptr, L"MFStartup failed.", kWindowTitle, MB_ICONERROR | MB_OK);
        CoUninitialize();
        return 1;
    }

    LogInit();
    Logf(L"==== Video Wallpaper %s starting ====", VIDEO_WALLPAPER_VERSION);

    QueryPerformanceFrequency(&g_qpcFreq);
#ifdef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
    g_highResTimer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
    if (!g_highResTimer) {
        Logf(L"High-resolution waitable timer unavailable; falling back to Sleep");
    }

    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        if (argc >= 3 && EqualsIgnoreCase(argv[1], L"--video")) {
            g_commandLineVideoOverride = argv[2];
        } else if (argc >= 2 && argv[1][0] != L'-') {
            g_commandLineVideoOverride = argv[1];
        }
        LocalFree(argv);
    }

    LoadConfig(g_commandLineVideoOverride);
    if (IsStartupEnabled()) {
        // Keep the Run entry pointing at the current exe if the folder was moved.
        SetStartupEnabled(true);
    }

    if (!RegisterWindowClasses(instance)) {
        MessageBoxW(nullptr, L"窗口类注册失败，详情见 wallpaper.log。", kWindowTitle,
                    MB_ICONERROR | MB_OK);
        ShutdownApp();
        CoUninitialize();
        CloseHandle(singleInstance);
        return 1;
    }
    if (!CreateController(instance)) {
        MessageBoxW(nullptr, L"控制器窗口创建失败，详情见 wallpaper.log。", kWindowTitle,
                    MB_ICONERROR | MB_OK);
        ShutdownApp();
        CoUninitialize();
        CloseHandle(singleInstance);
        return 1;
    }

    const SceneStatus startupStatus = CreateScenes(instance);
    if (startupStatus == SceneStatus::Failed) {
        RecreateScenes(instance, true, true);
        ShutdownApp();
        CoUninitialize();
        CloseHandle(singleInstance);
        return 1;
    }
    g_sceneIdle = startupStatus == SceneStatus::Idle;

    while (!g_quit) {
        PumpMessages();
        if (g_quit) {
            break;
        }

        const ULONGLONG nowTick = GetTickCount64();
        if (nowTick - g_lastEnvCheck >= kEnvCheckIntervalMs) {
            g_lastEnvCheck = nowTick;
            UpdateEnvironmentState();
        }

        if (g_forceReinit || g_reloadRequested) {
            g_forceReinit = false;
            if (g_reloadRequested) {
                g_reloadRequested = false;
                LoadConfig(g_commandLineVideoOverride);
            }
            RecreateScenes(instance, false, true);
            g_lastEnvCheck = 0;
            continue;
        }

        if (g_sceneIdle) {
            // Nothing to display; keep pumping messages so the tray stays responsive.
            WaitForMessages(200);
            continue;
        }

        if (g_instances.empty()) {
            RecreateScenes(instance, false);
            WaitForMessages(100);
            continue;
        }

        if (nowTick - g_lastLayerCheck >= kLayerCheckIntervalMs) {
            g_lastLayerCheck = nowTick;
            if (!SceneStillValid()) {
                Logf(L"Scene invalid; rebuilding");
                RecreateScenes(instance, false, true);
                g_lastEnvCheck = 0;
                continue;
            }
            if (g_layer.raised) {
                for (const auto& instancePtr : g_instances) {
                    ReassertLayerZOrder(instancePtr->render, g_layer);
                }
            }
        }

        LARGE_INTEGER nowQpc{};
        QueryPerformanceCounter(&nowQpc);
        bool requestRebuild = false;

        for (auto& instancePtr : g_instances) {
            auto& inst = *instancePtr;
            if (!inst.pipeline) {
                continue;
            }
            if (inst.paused) {
                inst.pacingReset = true;
                inst.hasNextDue = false;
                continue;
            }

            if (inst.pacingReset || !inst.hasNextDue) {
                inst.nextDue = nowQpc;
                inst.hasNextDue = true;
            }
            if (nowQpc.QuadPart < inst.nextDue.QuadPart) {
                continue;
            }

            VideoFrame frame;
            bool endOfStream = false;
            const HRESULT hr = inst.pipeline->ReadFrame(frame, endOfStream);
            if (FAILED(hr)) {
                LogHr(L"ReadFrame failed", hr);
                requestRebuild = true;
                break;
            }
            if (endOfStream) {
                Logf(L"%s video loop", InstanceLabel(inst).c_str());
                inst.pacingReset = true;
                inst.nextDue.QuadPart = nowQpc.QuadPart + 10000; // 1 ms
                inst.hasNextDue = true;
                continue;
            }
            if (!frame.sample) {
                inst.nextDue.QuadPart = nowQpc.QuadPart + 10000;
                inst.hasNextDue = true;
                continue;
            }

            bool deviceLost = false;
            if (!inst.pipeline->PresentFrame(frame, deviceLost)) {
                Logf(L"%s PresentFrame failed: %s",
                     InstanceLabel(inst).c_str(),
                     inst.pipeline->LastError().c_str());
                requestRebuild = true;
                break;
            }

            const double interval = inst.pipeline->FrameIntervalSeconds();
            const auto intervalTicks =
                static_cast<LONGLONG>(interval * static_cast<double>(g_qpcFreq.QuadPart));
            LARGE_INTEGER next{};
            if (inst.pacingReset) {
                inst.pacingReset = false;
                next.QuadPart = nowQpc.QuadPart + intervalTicks;
            } else {
                next.QuadPart = inst.nextDue.QuadPart + intervalTicks;
                if (next.QuadPart <= nowQpc.QuadPart) {
                    next.QuadPart = nowQpc.QuadPart + intervalTicks;
                }
            }
            inst.nextDue = next;
            inst.hasNextDue = true;
        }

        if (requestRebuild) {
            RecreateScenes(instance, false, true);
            g_lastEnvCheck = 0;
            WaitForMessages(50);
            continue;
        }

        LARGE_INTEGER waitTarget{};
        bool haveWaitTarget = false;
        for (const auto& instancePtr : g_instances) {
            const auto& inst = *instancePtr;
            if (inst.paused || !inst.pipeline || !inst.hasNextDue) {
                continue;
            }
            if (!haveWaitTarget || inst.nextDue.QuadPart < waitTarget.QuadPart) {
                waitTarget = inst.nextDue;
                haveWaitTarget = true;
            }
        }

        LARGE_INTEGER cap{};
        cap.QuadPart = nowQpc.QuadPart + static_cast<LONGLONG>(g_qpcFreq.QuadPart / 10); // 100 ms
        LARGE_INTEGER target = haveWaitTarget ? waitTarget : cap;
        if (target.QuadPart > cap.QuadPart) {
            target = cap;
        }
        if (target.QuadPart <= nowQpc.QuadPart) {
            target.QuadPart = nowQpc.QuadPart + 1;
        }
        WaitUntilQpc(target);
    }

    Logf(L"Shutting down");
    ShutdownApp();
    CoUninitialize();
    if (singleInstance) {
        ReleaseMutex(singleInstance);
        CloseHandle(singleInstance);
    }
    return 0;
}
