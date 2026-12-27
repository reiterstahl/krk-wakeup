#include "audio.hpp"
#include "audio_activity.hpp"
#include "audio_process.hpp"
#include "diagnostics.hpp"
#include "keep_alive.hpp"
#include "process_priority.hpp"
#include "pulse_worker.hpp"

#include <windows.h>
#include <audioclient.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wtsapi32.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <memory>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace KrkWakeup;

namespace {
constexpr wchar_t kClassName[] = L"KRKWakeupSettings";
constexpr wchar_t kRunName[] = L"KRKWakeup";
constexpr wchar_t kRunPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kTimerId = 1;
constexpr UINT kTrayId = 1;
constexpr int kDevice = 100;
constexpr int kRefresh = 101;
constexpr int kIdle = 102;
constexpr int kInterval = 103;
constexpr int kDuration = 104;
constexpr int kFrequency = 105;
constexpr int kLevel = 106;
constexpr int kEnabled = 107;
constexpr int kStartup = 108;
constexpr int kSave = 109;
constexpr int kTest = 110;
constexpr int kStatus = 111;
constexpr int kAdvanced = 112;
constexpr int kTone = 113;
constexpr int kActivity = 114;
constexpr int kKeepAlive = 115;
constexpr int kKeepFrequency = 116;
constexpr int kKeepLevel = 117;
constexpr int kIncident = 118;
constexpr int kMenuOpen = 201;
constexpr int kMenuToggle = 202;
constexpr int kMenuTest = 203;
constexpr int kMenuExit = 204;
constexpr int kMenuTone = 205;
constexpr int kMenuLog = 206;
constexpr int kMenuDiagnostics = 207;
constexpr int kMenuIncident = 208;
constexpr unsigned kSettingsVersion = 5;

struct Endpoint {
    std::wstring id;
    std::wstring name;
};

HWND g_window = nullptr;
Config g_config;
std::unique_ptr<PulseWorker> g_worker;
std::unique_ptr<AudioActivityMonitor> g_activity;
std::unique_ptr<KeepAliveStream> g_keepAlive;
std::wstring g_settingsPath;
std::vector<Endpoint> g_endpoints;
UINT g_taskbarCreated = 0;
HICON g_icon = nullptr;
HFONT g_fontBody = nullptr;
HFONT g_fontTitle = nullptr;
HFONT g_fontSmall = nullptr;
HBRUSH g_brushBackground = nullptr;
HBRUSH g_brushPanel = nullptr;
HBRUSH g_brushInput = nullptr;
bool g_expanded = false;
bool g_uiStartup = false;
bool g_uiKeepAlive = true;
KeepAliveState g_lastKeepAliveState = KeepAliveState::Off;
bool g_sessionNotifications = false;
HPOWERNOTIFY g_displayNotification = nullptr;
bool g_systemSuspended = false;
ULONGLONG g_suspendedAwakeTime = 0;
uint64_t g_lastActivityReport = 0;
AudioActivityState g_lastActivityState = AudioActivityState::Disabled;
bool g_stallReported = false;
Clock::time_point g_lastHeartbeat = Clock::now();
void SetExpanded(bool expanded);
constexpr int kClientWidth = 420;
constexpr int kClientCompactHeight = 410;
constexpr int kClientExpandedHeight = 760;
UINT g_dpi = 96;
struct ControlLayout { int id; RECT rect; };
std::vector<ControlLayout> g_controlLayouts;
int Scale(int value) { return MulDiv(value, static_cast<int>(g_dpi), 96); }
RECT ScaleRect(RECT rect) {
    return {Scale(rect.left), Scale(rect.top), Scale(rect.right), Scale(rect.bottom)};
}
void CreateUiFonts() {
    if (g_fontBody) DeleteObject(g_fontBody);
    if (g_fontTitle) DeleteObject(g_fontTitle);
    if (g_fontSmall) DeleteObject(g_fontSmall);
    g_fontBody = CreateFontW(-Scale(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontTitle = CreateFontW(-Scale(26), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontSmall = CreateFontW(-Scale(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}
void LayoutControls() {
    for (const auto& layout : g_controlLayouts) {
        HWND control = GetDlgItem(g_window, layout.id);
        if (!control) continue;
        RECT rect = ScaleRect(layout.rect);
        SetWindowPos(control, nullptr, rect.left, rect.top,
                     rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(layout.id == kActivity ? g_fontSmall : g_fontBody), TRUE);
    }
}


// The stream follows the saved settings: off while paused, with no output
// selected, or while Windows is suspended.
void ApplyKeepAlive() {
    if (!g_keepAlive) return;
    KeepAliveConfig config;
    config.endpointId = g_config.endpointId;
    config.enabled = g_config.enabled && g_config.keepAlive && !g_config.endpointId.empty();
    config.frequencyHz = g_config.keepAliveFrequencyHz;
    config.levelPercent = g_config.keepAliveLevelPercent;
    config.compensateVolume = g_config.compensateVolume;
    if (g_activity) config.program = g_activity->Program();
    g_keepAlive->Configure(config);
}

std::wstring ReadText(HWND control) {
    const int size = GetWindowTextLengthW(control);
    std::wstring value(static_cast<size_t>(size) + 1, L'\0');
    GetWindowTextW(control, value.data(), size + 1);
    value.resize(size);
    return value;
}

bool ParseUnsigned(const std::wstring& text, unsigned& value) {
    if (text.empty() || !std::all_of(text.begin(), text.end(), iswdigit)) return false;
    wchar_t* end = nullptr;
    const unsigned long parsed = wcstoul(text.c_str(), &end, 10);
    if (*end || parsed > 1000000) return false;
    value = static_cast<unsigned>(parsed);
    return true;
}

bool ParseTime(const std::wstring& text, unsigned& seconds) {
    const size_t colon = text.find(L':');
    if (colon == std::wstring::npos || text.find(L':', colon + 1) != std::wstring::npos)
        return false;
    unsigned minutes = 0, remainder = 0;
    if (!ParseUnsigned(text.substr(0, colon), minutes) ||
        !ParseUnsigned(text.substr(colon + 1), remainder) || remainder >= 60 ||
        minutes > 240) return false;
    seconds = minutes * 60 + remainder;
    return true;
}

std::wstring FormatTime(unsigned seconds) {
    wchar_t buffer[24];
    swprintf_s(buffer, L"%02u:%02u", seconds / 60, seconds % 60);
    return buffer;
}

unsigned ReadNumber(const wchar_t* key, unsigned fallback, unsigned low, unsigned high) {
    const unsigned value = GetPrivateProfileIntW(L"Settings", key, fallback,
                                                  g_settingsPath.c_str());
    return std::clamp(value, low, high);
}

bool InitSettingsPath() {
    PWSTR local = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE,
                                            nullptr, &local);
    if (FAILED(hr)) return false;
    std::wstring folder(local);
    CoTaskMemFree(local);
    folder += L"\\KRKWakeup";
    if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    g_settingsPath = folder + L"\\settings.ini";
    return true;
}

void LoadConfig() {
    wchar_t id[4096] = {};
    GetPrivateProfileStringW(L"Settings", L"EndpointId", L"", id,
                             static_cast<DWORD>(std::size(id)), g_settingsPath.c_str());
    g_config.endpointId = id;
    g_config.idleSeconds = ReadNumber(L"IdleSeconds", 1500, 60, 14400);
    g_config.intervalSeconds = ReadNumber(L"IntervalSeconds", 900, 10, 3600);
    g_config.durationMs = ReadNumber(L"DurationMs", 3000, 100, 5000);
    g_config.frequencyHz = ReadNumber(L"FrequencyHz", 80, 10, 15000);
    g_config.levelPercent = ReadNumber(L"LevelPercent", 1, 1, 10);
    g_config.enabled = ReadNumber(L"Enabled", 1, 0, 1) == 1;
    g_config.startup = ReadNumber(L"Startup", 1, 0, 1) == 1;
    g_config.diagnostics = ReadNumber(L"Diagnostics", 0, 0, 1) == 1;
    g_config.keepAlive = ReadNumber(L"KeepAlive", 1, 0, 1) == 1;
    g_config.keepAliveFrequencyHz = ReadNumber(L"KeepAliveFrequencyHz", 20, 10, 15000);
    g_config.keepAliveLevelPercent = ReadNumber(L"KeepAliveLevelPercent", 2, 0, 10);
    // Until v0.4.2 the tone also played under music, and 0 % was the default to
    // avoid that. It now plays only while the speakers rest, where it is needed.
    if (ReadNumber(L"SettingsVersion", 0, 0, 1000) < kSettingsVersion &&
        g_config.keepAliveLevelPercent == 0) g_config.keepAliveLevelPercent = 2;
    g_config.compensateVolume = ReadNumber(L"CompensateVolume", 1, 0, 1) == 1;
}

bool SaveConfig() {
    const auto write = [](const wchar_t* key, const std::wstring& value) {
        return WritePrivateProfileStringW(L"Settings", key, value.c_str(),
                                          g_settingsPath.c_str()) != 0;
    };
    return write(L"SettingsVersion", std::to_wstring(kSettingsVersion)) &&
           write(L"EndpointId", g_config.endpointId) &&
           write(L"IdleSeconds", std::to_wstring(g_config.idleSeconds)) &&
           write(L"IntervalSeconds", std::to_wstring(g_config.intervalSeconds)) &&
           write(L"DurationMs", std::to_wstring(g_config.durationMs)) &&
           write(L"FrequencyHz", std::to_wstring(g_config.frequencyHz)) &&
           write(L"LevelPercent", std::to_wstring(g_config.levelPercent)) &&
           write(L"Enabled", g_config.enabled ? L"1" : L"0") &&
           write(L"Startup", g_config.startup ? L"1" : L"0") &&
           write(L"Diagnostics", g_config.diagnostics ? L"1" : L"0") &&
           write(L"KeepAlive", g_config.keepAlive ? L"1" : L"0") &&
           write(L"KeepAliveFrequencyHz", std::to_wstring(g_config.keepAliveFrequencyHz)) &&
           write(L"KeepAliveLevelPercent", std::to_wstring(g_config.keepAliveLevelPercent)) &&
           write(L"CompensateVolume", g_config.compensateVolume ? L"1" : L"0");
}

std::wstring StartupCommand() {
    std::wstring executable(256, L'\0');
    for (;;) {
        const DWORD copied = GetModuleFileNameW(nullptr, executable.data(),
                                                 static_cast<DWORD>(executable.size()));
        if (copied == 0) return {};
        if (copied < executable.size()) {
            executable.resize(copied);
            break;
        }
        if (executable.size() >= 32768) return {};
        executable.resize(std::min<size_t>(executable.size() * 2, 32768));
    }
    std::wstring command = L"\"" + executable + L"\"";
    // Windows limits Run value command lines to 260 characters.
    return command.size() <= 260 ? command : std::wstring{};
}

bool IsStartupRegistered() {
    const std::wstring expected = StartupCommand();
    if (expected.empty()) return false;
    wchar_t registered[261] = {};
    DWORD bytes = sizeof(registered);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunPath, kRunName, RRF_RT_REG_SZ,
                     nullptr, registered, &bytes) != ERROR_SUCCESS) return false;
    return _wcsicmp(registered, expected.c_str()) == 0;
}

bool SetStartup(bool enabled) {
    const std::wstring command = enabled ? StartupCommand() : std::wstring{};
    if (enabled && command.empty()) return false;
    if (enabled && IsStartupRegistered()) return true;
    HKEY key = nullptr;
    LONG result = RegCreateKeyExW(HKEY_CURRENT_USER, kRunPath, 0, nullptr, 0,
                                  KEY_SET_VALUE, nullptr, &key, nullptr);
    if (result != ERROR_SUCCESS) return false;
    if (enabled) {
        result = RegSetValueExW(key, kRunName, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(command.c_str()),
                                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(key, kRunName);
        if (result == ERROR_FILE_NOT_FOUND) result = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

std::vector<Endpoint> EnumerateEndpoints() {
    std::vector<Endpoint> endpoints;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator)))) return endpoints;
    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE,
                                               &collection))) return endpoints;
    UINT count = 0;
    if (FAILED(collection->GetCount(&count))) return endpoints;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(collection->Item(i, &device))) continue;
        LPWSTR rawId = nullptr;
        if (FAILED(device->GetId(&rawId))) continue;
        std::wstring id(rawId);
        CoTaskMemFree(rawId);
        std::wstring name = id;
        ComPtr<IPropertyStore> properties;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
            PROPVARIANT value;
            PropVariantInit(&value);
            if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) &&
                value.vt == VT_LPWSTR && value.pwszVal) name = value.pwszVal;
            PropVariantClear(&value);
        }
        endpoints.push_back({std::move(id), std::move(name)});
    }
    return endpoints;
}

void RefreshEndpoints() {
    HWND combo = GetDlgItem(g_window, kDevice);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    g_endpoints = EnumerateEndpoints();
    int selected = -1;
    for (size_t i = 0; i < g_endpoints.size(); ++i) {
        const LRESULT index = SendMessageW(combo, CB_ADDSTRING, 0,
                                           reinterpret_cast<LPARAM>(g_endpoints[i].name.c_str()));
        if (index != CB_ERR && g_endpoints[i].id == g_config.endpointId)
            selected = static_cast<int>(index);
    }
    if (selected < 0 && !g_config.endpointId.empty()) {
        g_endpoints.push_back({g_config.endpointId, L"Salida guardada (no disponible)"});
        selected = static_cast<int>(SendMessageW(combo, CB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(g_endpoints.back().name.c_str())));
    }
    if (selected >= 0) SendMessageW(combo, CB_SETCURSEL, selected, 0);
}

void UpdateFields() {
    SetWindowTextW(GetDlgItem(g_window, kIdle), FormatTime(g_config.idleSeconds).c_str());
    SetWindowTextW(GetDlgItem(g_window, kInterval), FormatTime(g_config.intervalSeconds).c_str());
    SetWindowTextW(GetDlgItem(g_window, kDuration), std::to_wstring(g_config.durationMs).c_str());
    SetWindowTextW(GetDlgItem(g_window, kFrequency), std::to_wstring(g_config.frequencyHz).c_str());
    SetWindowTextW(GetDlgItem(g_window, kLevel), std::to_wstring(g_config.levelPercent).c_str());
    SetWindowTextW(GetDlgItem(g_window, kKeepFrequency), std::to_wstring(g_config.keepAliveFrequencyHz).c_str());
    SetWindowTextW(GetDlgItem(g_window, kKeepLevel), std::to_wstring(g_config.keepAliveLevelPercent).c_str());
    g_uiStartup = g_config.startup && IsStartupRegistered();
    g_uiKeepAlive = g_config.keepAlive;
    InvalidateRect(GetDlgItem(g_window, kKeepAlive), nullptr, TRUE);
    InvalidateRect(GetDlgItem(g_window, kEnabled), nullptr, TRUE);
    InvalidateRect(GetDlgItem(g_window, kStartup), nullptr, TRUE);
}

void ShowSettings() {
    SetExpanded(false);
    RefreshEndpoints();
    UpdateFields();
    ShowWindow(g_window, SW_SHOWNORMAL);
    SetForegroundWindow(g_window);
}

void ShowInputError(const wchar_t* message) {
    MessageBoxW(g_window, message, L"KRK Wakeup", MB_OK | MB_ICONWARNING);
}

bool SaveFromWindow(bool manualTestFollows = false) {
    const LRESULT selected = SendMessageW(GetDlgItem(g_window, kDevice), CB_GETCURSEL, 0, 0);
    if (selected == CB_ERR || static_cast<size_t>(selected) >= g_endpoints.size()) {
        ShowInputError(L"Selecciona la salida USB del SMSL SU-1.");
        return false;
    }
    Config candidate = g_config;
    candidate.endpointId = g_endpoints[static_cast<size_t>(selected)].id;
    if (!ParseTime(ReadText(GetDlgItem(g_window, kIdle)), candidate.idleSeconds) ||
        candidate.idleSeconds < 60 || candidate.idleSeconds > 14400) {
        ShowInputError(L"Introduce el reposo estimado como mm:ss, entre 01:00 y 240:00.");
        return false;
    }
    if (!ParseTime(ReadText(GetDlgItem(g_window, kInterval)), candidate.intervalSeconds) ||
        candidate.intervalSeconds < 10 || candidate.intervalSeconds > 3600) {
        ShowInputError(L"Introduce el intervalo como mm:ss, entre 00:10 y 60:00.");
        return false;
    }
    if (!ParseUnsigned(ReadText(GetDlgItem(g_window, kDuration)), candidate.durationMs) ||
        candidate.durationMs < 100 || candidate.durationMs > 5000) {
        ShowInputError(L"La duración debe estar entre 100 y 5000 ms.");
        return false;
    }
    if (!ParseUnsigned(ReadText(GetDlgItem(g_window, kFrequency)), candidate.frequencyHz) ||
        candidate.frequencyHz < 10 || candidate.frequencyHz > 15000) {
        ShowInputError(L"La frecuencia debe estar entre 10 y 15000 Hz.");
        return false;
    }
    if (!ParseUnsigned(ReadText(GetDlgItem(g_window, kLevel)), candidate.levelPercent) ||
        candidate.levelPercent < 1 || candidate.levelPercent > 10) {
        ShowInputError(L"El nivel digital debe estar entre 1 % y 10 %.");
        return false;
    }
    if (!ParseUnsigned(ReadText(GetDlgItem(g_window, kKeepFrequency)), candidate.keepAliveFrequencyHz) ||
        candidate.keepAliveFrequencyHz < 10 || candidate.keepAliveFrequencyHz > 15000) {
        ShowInputError(L"La frecuencia del tono debe estar entre 10 y 15000 Hz.");
        return false;
    }
    if (!ParseUnsigned(ReadText(GetDlgItem(g_window, kKeepLevel)), candidate.keepAliveLevelPercent) ||
        candidate.keepAliveLevelPercent > 10) {
        ShowInputError(L"El nivel del tono debe estar entre 0 % y 10 %. Con 0 solo se mantiene abierto el DAC.");
        return false;
    }
    candidate.keepAlive = g_uiKeepAlive;
    candidate.enabled = g_config.enabled;
    candidate.startup = g_uiStartup;
    if (!SetStartup(candidate.startup)) {
        ShowInputError(L"No se pudo actualizar el inicio con Windows.");
        return false;
    }
    const Config previous = g_config;
    g_config = candidate;
    if (!SaveConfig()) {
        g_config = previous;
        SetStartup(previous.startup);
        ShowInputError(L"No se pudo guardar la configuración.");
        return false;
    }
    if (g_activity) g_activity->Configure(g_config.endpointId, !g_config.endpointId.empty() && !g_systemSuspended, g_config.levelPercent);
    g_worker->Configure(g_config, manualTestFollows);
    ApplyKeepAlive();
    InvalidateRect(g_window, nullptr, FALSE);
    if (PulseSchedule::EffectiveInterval(candidate.intervalSeconds, true) >= candidate.idleSeconds)
        MessageBoxW(g_window, L"El intervalo iguala o supera el reposo estimado. Los parlantes podrían apagarse antes del siguiente pulso.",
                    L"KRK Wakeup", MB_OK | MB_ICONWARNING);
    return true;
}

void AddTrayIcon() {
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = g_window;
    data.uID = kTrayId;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = kTrayMessage;
    data.hIcon = g_icon;
    wcscpy_s(data.szTip, L"KRK Wakeup");
    if (Shell_NotifyIconW(NIM_ADD, &data)) {
        data.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &data);
    }
}

void RemoveTrayIcon() {
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = g_window;
    data.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &data);
}

const char* ActivityStateName(AudioActivityState state) {
    switch (state) {
    case AudioActivityState::Disabled: return "disabled";
    case AudioActivityState::Unknown: return "unknown";
    case AudioActivityState::Quiet: return "quiet_sample";
    case AudioActivityState::Active: return "active_sample";
    case AudioActivityState::Unavailable: return "unavailable";
    }
    return "unknown";
}

std::string ActivitySummary(const AudioActivitySnapshot& audio, uint64_t tick) {
    char error[24];
    std::snprintf(error, sizeof(error), "0x%08lX", static_cast<unsigned long>(audio.error));
    const char* coverage = audio.coverage == AudioMeterCoverage::SharedAndExclusive ? "shared_and_exclusive"
                         : audio.coverage == AudioMeterCoverage::SharedModeOnly ? "shared_only" : "unknown";
    return std::string("state=") + ActivityStateName(audio.state) + " stage=" + audio.stage +
        " hr=" + error + " coverage=" + coverage + " sample_peak=" + std::to_string(audio.peak) +
        " last_audio_utc=" + (audio.hasLastActivity ? audio.lastActivityUtc : "unknown") +
        " last_audio_age_ms=" + (audio.hasLastActivity ? std::to_string(tick - audio.lastActivityTickMs) : "unknown") +
        " program_known=" + std::to_string(audio.programKnown) +
        " program_sessions=" + std::to_string(audio.programSessions) +
        " program_peak_pct=" + std::to_string(audio.programPeak * 100) +
        " program_audible_age_ms=" + (audio.lastAudibleTickMs ? std::to_string(tick - audio.lastAudibleTickMs) : "never") +
        " program_useful_age_ms=" + (audio.lastUsefulTickMs ? std::to_string(tick - audio.lastUsefulTickMs) : "never") +
        " default_output_known=" + std::to_string(audio.defaultOutputKnown) +
        " selected_is_default=" + std::to_string(audio.selectedIsDefault) +
        " poll_age_ms=" + (audio.lastPollTickMs ? std::to_string(tick - audio.lastPollTickMs) : "unknown") +
        " progress_age_ms=" + (audio.lastProgressTickMs ? std::to_string(tick - audio.lastProgressTickMs) : "unknown") +
        " attempt_age_ms=" + (audio.attemptStartedTickMs ? std::to_string(tick - audio.attemptStartedTickMs) : "unknown") +
        " endpoint_muted=" + (audio.endpointMuteKnown ? std::to_string(audio.endpointMuted) : "unknown") +
        " endpoint_volume_pct=" + (audio.endpointVolumeKnown ? std::to_string(audio.endpointVolume * 100) : "unknown");
}

std::string KeepAliveSummary(const KeepAliveSnapshot& keep, uint64_t tick) {
    char error[24];
    std::snprintf(error, sizeof(error), "0x%08lX", static_cast<unsigned long>(keep.error));
    const bool running = keep.runningSinceTickMs != 0;
    return std::string("keepalive_state=") + KeepAliveStateName(keep.state) + " keepalive_stage=" + keep.stage +
        " keepalive_hr=" + error +
        " keepalive_running_ms=" + (running ? std::to_string(tick - keep.runningSinceTickMs) : "0") +
        " keepalive_played_ms=" + (keep.playedKnown ? std::to_string(keep.playedMs) : "unknown") +
        " keepalive_tone=" + std::to_string(keep.toneOn) +
        " keepalive_tone_wanted=" + std::to_string(keep.toneWanted) +
        " keepalive_digital_level_pct=" + std::to_string(keep.digitalLevel * 100) +
        " keepalive_path_gain=" + (keep.pathGainKnown ? std::to_string(keep.pathGain) : "unknown") +
        " keepalive_limited=" + std::to_string(keep.limited) +
        " keepalive_underruns=" + std::to_string(keep.underruns) +
        " keepalive_connections=" + std::to_string(keep.connections) +
        " keepalive_failures=" + std::to_string(keep.failures);
}

// The applied state in words, so it can be checked without opening a log.
std::wstring KeepAliveText(const KeepAliveSnapshot& keep) {
    if (g_config.endpointId.empty()) return L"";
    if (!g_config.keepAlive) return L"Señal en reposo: desactivada";
    if (!g_config.enabled) return L"Señal en reposo: en pausa";
    switch (keep.state) {
    case KeepAliveState::Running: {
        if (keep.levelPercent == 0) return L"Señal en reposo: sin tono (nivel 0 %)";
        if (!keep.toneWanted) return L"Señal en reposo: sin tono, hay audio sonando";
        if (keep.limited) return L"Señal en reposo: débil, sube el volumen de Windows";
        if (keep.toneOn) return L"Señal en reposo: tono de " + std::to_wstring(keep.frequencyHz) + L" Hz al " +
            std::to_wstring(keep.levelPercent) + L" %";
        const uint64_t now = GetTickCount64();
        return L"Señal en reposo: próximo tono en " + FormatTime(static_cast<unsigned>(
            keep.nextToneTickMs > now ? (keep.nextToneTickMs - now + 999) / 1000 : 0));
    }
    case KeepAliveState::Muted: return L"Señal en reposo: silenciada en Windows";
    case KeepAliveState::Unavailable: return L"Señal en reposo: salida no disponible";
    case KeepAliveState::InUse: return L"Señal en reposo: salida en uso exclusivo";
    case KeepAliveState::Stalled: return L"Señal en reposo: sin respuesta, reintentando";
    case KeepAliveState::Error: {
        wchar_t text[64];
        swprintf_s(text, L"Señal en reposo: error 0x%08lX", static_cast<unsigned long>(keep.error));
        return text;
    }
    case KeepAliveState::Connecting: return L"Señal en reposo: conectando…";
    case KeepAliveState::Off: break;
    }
    return L"Señal en reposo: detenida";
}

void UpdateStatus() {
    if (!g_worker) return;
    const Status status = g_worker->Snapshot();
    const KeepAliveSnapshot keep = g_keepAlive ? g_keepAlive->Snapshot() : KeepAliveSnapshot{};
    const auto audio = g_activity ? g_activity->Snapshot() : AudioActivitySnapshot{};
    const uint64_t tick = GetTickCount64();
    std::wstring activity;
    if (g_config.endpointId.empty()) activity = L"Audio de otras apps: selecciona una salida";
    else if (audio.state == AudioActivityState::Unavailable) activity = L"Monitor de audio: salida no disponible";
    else if (audio.state == AudioActivityState::Unknown) activity =
        std::strcmp(audio.stage, "activity_stalled") == 0 ? L"Monitor de audio sin respuesta" : L"Monitor de audio: esperando una lectura";
    else if (audio.endpointMuteKnown && audio.endpointMuted) activity = L"Salida silenciada en Windows";
    else if (audio.lastAudibleTickMs) {
        const uint64_t age = tick > audio.lastAudibleTickMs ? (tick - audio.lastAudibleTickMs) / 1000 : 0;
        activity = age < 3 ? std::wstring(L"Audio de otras apps: sonando")
            : L"Audio de otras apps hace " + FormatTime(static_cast<unsigned>(std::min<uint64_t>(age, 999999)));
    } else activity = L"Audio de otras apps: ninguno";
    if (!g_config.endpointId.empty())
        activity += L" · pulso cada " + FormatTime(status.effectiveIntervalSeconds);
    SetWindowTextW(GetDlgItem(g_window, kActivity), activity.c_str());
    if (audio.state != g_lastActivityState || keep.state != g_lastKeepAliveState ||
        tick - g_lastActivityReport >= 10000) {
        LogSample("endpoint_observation", ActivitySummary(audio, tick) + " " + KeepAliveSummary(keep, tick));
        g_lastKeepAliveState = keep.state;
        g_lastActivityState = audio.state;
        g_lastActivityReport = tick;
    }
    std::wstring message = status.message;
    const auto now = Clock::now();
    if (status.busy && now - status.started > std::chrono::seconds(15)) {
        message = L"Recuperando un envío sin respuesta…";
        if (!g_stallReported) LogEvent("audio_unresponsive");
        g_stallReported = true;
    } else g_stallReported = false;
    if (status.suspended) message = L"Esperando reanudación de Windows.";
    if (now - g_lastHeartbeat >= std::chrono::seconds(30)) {
        LogEvent("heartbeat", "enabled=" + std::to_string(g_config.enabled) +
            " busy=" + std::to_string(status.busy) + " suspended=" + std::to_string(status.suspended) +
            " display_state=" + std::to_string(status.displayState) +
            " protection=" + std::to_string(status.protectionRequired) +
            " resting=" + std::to_string(status.resting) +
            " effective_interval_s=" + std::to_string(status.effectiveIntervalSeconds) +
            " next_in_s=" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(status.next - now).count()) +
            " last_pulse_utc=" + (status.hasSuccess ? status.lastSuccessUtc : "unknown") +
            " last_pulse_age_ms=" + (status.hasSuccess ? std::to_string(tick - status.lastSuccessTickMs) : "unknown") +
            " " + ActivitySummary(audio, tick) + " " + KeepAliveSummary(keep, tick));
        g_lastHeartbeat = now;
    }
    if (status.hasNext && g_config.enabled) {
        auto remaining = std::chrono::duration_cast<std::chrono::seconds>(status.next - Clock::now()).count();
        if (remaining < 0) remaining = 0;
        message += L"  Próximo: " + FormatTime(static_cast<unsigned>(remaining));
    }
    const std::wstring keepText = KeepAliveText(keep);
    SetWindowTextW(GetDlgItem(g_window, kStatus),
                   (keepText.empty() ? message : message + L"\r\n" + keepText).c_str());
    if (!keepText.empty()) message += L" — " + keepText;
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = g_window;
    data.uID = kTrayId;
    data.uFlags = NIF_TIP;
    const std::wstring tip = L"KRK Wakeup — " + message;
    wcsncpy_s(data.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void ToggleDiagnostics() {
    const bool enabled = !g_config.diagnostics;
    if (!WritePrivateProfileStringW(L"Settings", L"Diagnostics", enabled ? L"1" : L"0", g_settingsPath.c_str())) {
        ShowInputError(L"No se pudo guardar la opción de diagnóstico.");
        return;
    }
    if (!SetDiagnosticsEnabled(enabled)) {
        WritePrivateProfileStringW(L"Settings", L"Diagnostics", g_config.diagnostics ? L"1" : L"0", g_settingsPath.c_str());
        ShowInputError(L"No se pudo crear el registro de diagnóstico.");
        return;
    }
    g_config.diagnostics = enabled;
    if (enabled) {
        LogEvent("instance_snapshot", ConfigSummary(g_config));
        g_lastActivityReport = 0;
        g_lastHeartbeat = Clock::now() - std::chrono::seconds(30);
        UpdateStatus();
    }
}

// The speakers turned off: keep what led to it before it is forgotten.
void ReportIncident() {
    const uint64_t tick = GetTickCount64();
    std::string details = ConfigSummary(g_config);
    if (g_activity) details += " " + ActivitySummary(g_activity->Snapshot(), tick);
    if (g_keepAlive) details += " " + KeepAliveSummary(g_keepAlive->Snapshot(), tick);
    const std::wstring path = SaveIncident(details);
    if (path.empty()) {
        ShowInputError(L"No se pudo guardar el registro del apagado.");
        return;
    }
    const std::wstring arguments = L"/select,\"" + path + L"\"";
    ShellExecuteW(g_window, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
}

ULONGLONG AwakeTime() {
    // Does not advance while the computer sleeps. In units of 100 ns.
    ULONGLONG time = 0;
    QueryUnbiasedInterruptTime(&time);
    return time;
}

void ResumeAudio() {
    g_systemSuspended = false;
    if (g_activity) {
        g_activity->Configure(g_config.endpointId, !g_config.endpointId.empty(), g_config.levelPercent);
        g_activity->Resume();
    }
    if (g_worker) g_worker->Resume();
    if (g_keepAlive) g_keepAlive->Resume();
}

void ToggleEnabled() {
    if (g_config.endpointId.empty()) {
        ShowSettings();
        return;
    }
    g_config.enabled = !g_config.enabled;
    if (!SaveConfig()) ShowInputError(L"No se pudo guardar la configuración.");
    g_worker->Configure(g_config);
    ApplyKeepAlive();
    InvalidateRect(GetDlgItem(g_window, kEnabled), nullptr, TRUE);
    InvalidateRect(g_window, nullptr, FALSE);
    UpdateStatus();
}

void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_OWNERDRAW, kMenuOpen, L"Configuración…");
    AppendMenuW(menu, MF_OWNERDRAW, kMenuToggle,
                g_config.enabled ? L"Pausar" : L"Activar");
    AppendMenuW(menu, MF_OWNERDRAW, kMenuTone, L"Probar tono");
    AppendMenuW(menu, MF_OWNERDRAW, kMenuTest, L"Probar pulso");
    AppendMenuW(menu, MF_OWNERDRAW, kMenuIncident, L"Se apagaron: guardar registro");
    AppendMenuW(menu, MF_OWNERDRAW, kMenuDiagnostics,
                g_config.diagnostics ? L"Desactivar diagnóstico" : L"Activar diagnóstico");
    AppendMenuW(menu, MF_OWNERDRAW, kMenuLog, L"Abrir registros");
    AppendMenuW(menu, MF_OWNERDRAW, kMenuExit, L"Salir");
    POINT point;
    GetCursorPos(&point);
    SetForegroundWindow(g_window);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, point.x, point.y,
                   0, g_window, nullptr);
    DestroyMenu(menu);
    PostMessageW(g_window, WM_NULL, 0, 0);
}

void PaintText(HDC dc, const wchar_t* text, RECT area, HFONT font, COLORREF color,
               UINT flags = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS) {
    const HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &area, flags);
    SelectObject(dc, oldFont);
}

void PaintRounded(HDC dc, RECT area, COLORREF fill, COLORREF border, int radius) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    const HGDIOBJ oldBrush = SelectObject(dc, brush);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, area.left, area.top, area.right, area.bottom, radius, radius);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void PaintWindow(HWND window) {
    PAINTSTRUCT paint;
    HDC screen = BeginPaint(window, &paint);
    RECT client;
    GetClientRect(window, &client);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, client.right, client.bottom);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    FillRect(dc, &client, g_brushBackground);

    constexpr COLORREF text = RGB(245, 245, 242);
    constexpr COLORREF muted = RGB(145, 151, 153);
    constexpr COLORREF hairline = RGB(37, 42, 44);
    auto label = [&](const wchar_t* value, RECT logical, HFONT font, COLORREF color) {
        PaintText(dc, value, ScaleRect(logical), font, color);
    };
    auto panel = [&](RECT logical, COLORREF fill, int radius) {
        PaintRounded(dc, ScaleRect(logical), fill, hairline, Scale(radius));
    };
    label(L"KRK Wakeup", {18, 16, 300, 48}, g_fontTitle, text);
    label(L"Mantén despiertos tus parlantes", {19, 49, 400, 70}, g_fontSmall, muted);
    panel({18, 82, 402, 143}, RGB(17, 20, 21), 17);
    HBRUSH dot = CreateSolidBrush(g_config.enabled && !g_config.endpointId.empty()
                                 ? RGB(241, 204, 73) : RGB(100, 108, 110));
    RECT dotRect = ScaleRect({32, 97, 41, 106});
    FillRect(dc, &dotRect, dot);
    DeleteObject(dot);
    label(L"SALIDA DE AUDIO", {18, 153, 402, 173}, g_fontSmall, muted);
    label(L"INTERVALO CON AUDIO", {18, 218, 284, 251}, g_fontSmall, muted);
    panel({293, 218, 402, 252}, RGB(19, 22, 23), 9);
    label(L"PRUEBAS Y REGISTRO", {18, 255, 402, 276}, g_fontSmall, muted);

    if (g_expanded) {
        HPEN line = CreatePen(PS_SOLID, std::max(1, Scale(1)), hairline);
        const HGDIOBJ oldPen = SelectObject(dc, line);
        MoveToEx(dc, Scale(18), Scale(410), nullptr);
        LineTo(dc, Scale(402), Scale(410));
        SelectObject(dc, oldPen);
        DeleteObject(line);
        label(L"AJUSTES DE SEÑAL", {18, 420, 402, 440}, g_fontSmall, muted);
        label(L"Reposo estimado (mm:ss)", {18, 446, 285, 478}, g_fontBody, text);
        label(L"Duración del pulso (ms)", {18, 484, 285, 516}, g_fontBody, text);
        label(L"Frecuencia del pulso (Hz)", {18, 522, 285, 554}, g_fontBody, text);
        label(L"Nivel del pulso (%)", {18, 560, 285, 592}, g_fontBody, text);
        label(L"Señal en reposo", {18, 598, 300, 630}, g_fontBody, text);
        label(L"Frecuencia del tono (Hz)", {18, 636, 285, 668}, g_fontBody, text);
        label(L"Nivel del tono (%)", {18, 674, 285, 706}, g_fontBody, text);
        label(L"Iniciar con Windows", {18, 714, 300, 746}, g_fontBody, text);
        for (int top : {446, 484, 522, 560, 636, 674})
            panel({293, top, 402, top + 32}, RGB(19, 22, 23), 9);
    }
    BitBlt(screen, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    EndPaint(window, &paint);
}

void PaintButton(const DRAWITEMSTRUCT* item) {
    const int id = static_cast<int>(item->CtlID);
    COLORREF fill = RGB(23, 27, 28);
    COLORREF border = RGB(42, 47, 49);
    COLORREF foreground = RGB(238, 240, 237);
    const bool on = id == kEnabled && g_config.enabled && !g_config.endpointId.empty();
    const bool selected = (item->itemState & ODS_SELECTED) != 0;
    if (id == kSave || on) {
        fill = selected ? RGB(207, 172, 48) : RGB(241, 204, 73);
        border = fill;
        foreground = RGB(13, 15, 15);
    } else if (selected) {
        fill = RGB(38, 44, 45);
    }
    FillRect(item->hDC, &item->rcItem, g_brushBackground);
    PaintRounded(item->hDC, item->rcItem, fill, border, Scale(10));
    std::wstring label = ReadText(item->hwndItem);
    if (id == kEnabled) label = g_config.endpointId.empty() ? L"Sin salida"
                                  : g_config.enabled ? L"Activo" : L"Pausado";
    if (id == kStartup) label = g_uiStartup ? L"Sí" : L"No";
    if (id == kKeepAlive) label = g_uiKeepAlive ? L"Sí" : L"No";
    RECT area = item->rcItem;
    PaintText(item->hDC, label.c_str(), area, g_fontBody, foreground,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    if (item->itemState & ODS_FOCUS) {
        RECT focus = area;
        InflateRect(&focus, -Scale(3), -Scale(3));
        DrawFocusRect(item->hDC, &focus);
    }
}

void PaintMenuItem(const DRAWITEMSTRUCT* item) {
    const bool selected = (item->itemState & ODS_SELECTED) != 0;
    HBRUSH background = CreateSolidBrush(selected ? RGB(37, 43, 44)
                                                : RGB(12, 14, 15));
    FillRect(item->hDC, &item->rcItem, background);
    DeleteObject(background);
    const auto* label = reinterpret_cast<const wchar_t*>(item->itemData);
    RECT textArea = item->rcItem;
    textArea.left += Scale(17);
    textArea.right -= Scale(12);
    PaintText(item->hDC, label ? label : L"", textArea, g_fontBody,
              selected ? RGB(241, 204, 73) : RGB(239, 241, 239));
}

void PaintCombo(const DRAWITEMSTRUCT* item) {
    const bool selected = (item->itemState & ODS_SELECTED) != 0;
    HBRUSH fill = CreateSolidBrush(selected ? RGB(37, 43, 44) : RGB(19, 22, 23));
    FillRect(item->hDC, &item->rcItem, fill);
    DeleteObject(fill);
    const std::wstring label = item->itemID == static_cast<UINT>(-1) ||
                               item->itemID >= g_endpoints.size()
        ? L"Seleccionar salida…" : g_endpoints[item->itemID].name;
    RECT area = item->rcItem;
    area.left += Scale(10);
    area.right -= Scale(8);
    PaintText(item->hDC, label.c_str(), area, g_fontBody,
              item->itemID == static_cast<UINT>(-1) ? RGB(145, 151, 153)
                                                        : RGB(245, 245, 242));
}

LRESULT CALLBACK ComboSubclass(HWND combo, UINT message, WPARAM wparam,
                              LPARAM lparam, UINT_PTR id, DWORD_PTR) {
    const LRESULT result = DefSubclassProc(combo, message, wparam, lparam);
    if (message == WM_PAINT || message == WM_NCPAINT) {
        RECT bounds;
        GetWindowRect(combo, &bounds);
        const int width = bounds.right - bounds.left;
        const int height = bounds.bottom - bounds.top;
        HDC dc = GetWindowDC(combo);
        if (dc && width > Scale(28) && height > Scale(12)) {
            HBRUSH background = CreateSolidBrush(RGB(19, 22, 23));
            RECT arrow = {width - Scale(28), Scale(2), width - Scale(2), height - Scale(2)};
            FillRect(dc, &arrow, background);
            DeleteObject(background);
            HPEN pen = CreatePen(PS_SOLID, std::max(1, Scale(2)), RGB(221, 225, 221));
            const HGDIOBJ oldPen = SelectObject(dc, pen);
            const int centerX = width - Scale(15);
            const int centerY = height / 2;
            MoveToEx(dc, centerX - Scale(5), centerY - Scale(2), nullptr);
            LineTo(dc, centerX, centerY + Scale(3));
            LineTo(dc, centerX + Scale(5), centerY - Scale(2));
            SelectObject(dc, oldPen);
            DeleteObject(pen);
            HBRUSH border = CreateSolidBrush(RGB(45, 51, 53));
            RECT frame = {0, 0, width, height};
            FrameRect(dc, &frame, border);
            DeleteObject(border);
            ReleaseDC(combo, dc);
        }
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(combo, ComboSubclass, id);
    return result;
}

void SetExpanded(bool expanded) {
    g_expanded = expanded;
    for (const int id : {kIdle, kDuration, kFrequency, kLevel, kKeepAlive, kKeepFrequency, kKeepLevel, kStartup})
        ShowWindow(GetDlgItem(g_window, id), expanded ? SW_SHOW : SW_HIDE);
    SetWindowTextW(GetDlgItem(g_window, kAdvanced),
                   expanded ? L"Menos ajustes" : L"Más ajustes");
    RECT bounds = {0, 0, Scale(kClientWidth),
                   Scale(expanded ? kClientExpandedHeight : kClientCompactHeight)};
    AdjustWindowRectExForDpi(&bounds, static_cast<DWORD>(GetWindowLongW(g_window, GWL_STYLE)),
                             FALSE, static_cast<DWORD>(GetWindowLongW(g_window, GWL_EXSTYLE)), g_dpi);
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    RECT position{};
    GetWindowRect(g_window, &position);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromWindow(g_window, MONITOR_DEFAULTTONEAREST), &monitor)) {
        position.left = std::max(monitor.rcWork.left,
                                 std::min(position.left, monitor.rcWork.right - width));
        position.top = std::max(monitor.rcWork.top,
                                std::min(position.top, monitor.rcWork.bottom - height));
    }
    SetWindowPos(g_window, nullptr, position.left, position.top, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g_window, nullptr, TRUE);
}

void AddControl(const wchar_t* klass, const wchar_t* title, DWORD style,
                int x, int y, int width, int height, int id) {
    g_controlLayouts.push_back({id, {x, y, x + width, y + height}});
    HWND control = CreateWindowExW(0, klass, title, WS_CHILD | WS_VISIBLE | style,
                                   Scale(x), Scale(y), Scale(width), Scale(height), g_window,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(id == kActivity ? g_fontSmall : g_fontBody), TRUE);
}

void BuildWindow() {
    AddControl(L"BUTTON", L"Activo", BS_OWNERDRAW | WS_TABSTOP,
               312, 20, 90, 34, kEnabled);
    AddControl(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 48, 90, 346, 46, kStatus);
    AddControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED |
               CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP,
               18, 178, 344, 210, kDevice);
    SetWindowSubclass(GetDlgItem(g_window, kDevice), ComboSubclass, 1, 0);
    AddControl(L"BUTTON", L"↻", BS_OWNERDRAW | WS_TABSTOP,
               370, 178, 32, 32, kRefresh);
    AddControl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
               301, 225, 94, 22, kInterval);
    AddControl(L"BUTTON", L"Probar tono", BS_OWNERDRAW | WS_TABSTOP,
               18, 280, 122, 38, kTone);
    AddControl(L"BUTTON", L"Probar pulso", BS_OWNERDRAW | WS_TABSTOP,
               149, 280, 122, 38, kTest);
    AddControl(L"BUTTON", L"Se apagaron", BS_OWNERDRAW | WS_TABSTOP,
               280, 280, 122, 38, kIncident);
    AddControl(L"BUTTON", L"Guardar", BS_OWNERDRAW | WS_TABSTOP,
               18, 330, 186, 38, kSave);
    AddControl(L"BUTTON", L"Más ajustes", BS_OWNERDRAW | WS_TABSTOP,
               216, 330, 186, 38, kAdvanced);
    AddControl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
               301, 451, 94, 22, kIdle);
    AddControl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
               301, 489, 94, 22, kDuration);
    AddControl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
               301, 527, 94, 22, kFrequency);
    AddControl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
               301, 565, 94, 22, kLevel);
    AddControl(L"BUTTON", L"Sí", BS_OWNERDRAW | WS_TABSTOP,
               342, 598, 60, 32, kKeepAlive);
    AddControl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
               301, 641, 94, 22, kKeepFrequency);
    AddControl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
               301, 679, 94, 22, kKeepLevel);
    AddControl(L"BUTTON", L"No", BS_OWNERDRAW | WS_TABSTOP,
               342, 714, 60, 32, kStartup);
    AddControl(L"STATIC", L"Audio de otras apps: esperando lectura", SS_LEFT | SS_ENDELLIPSIS,
               18, 380, 384, 20, kActivity);
    UpdateFields();
    SetExpanded(false);
}

LRESULT CALLBACK WindowProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == g_taskbarCreated && g_taskbarCreated) {
        AddTrayIcon();
        return 0;
    }
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintWindow(window);
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        if (GetDlgCtrlID(reinterpret_cast<HWND>(lparam)) == kActivity) {
            SetTextColor(dc, RGB(145, 151, 153));
            SetBkColor(dc, RGB(0, 0, 0));
            return reinterpret_cast<LRESULT>(g_brushBackground);
        }
        SetTextColor(dc, RGB(242, 243, 240));
        SetBkColor(dc, RGB(17, 20, 21));
        return reinterpret_cast<LRESULT>(g_brushPanel);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, RGB(242, 243, 240));
        SetBkColor(dc, RGB(19, 22, 23));
        return reinterpret_cast<LRESULT>(g_brushInput);
    }
    case WM_MEASUREITEM: {
        auto* item = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
        if (item && item->CtlType == ODT_MENU) {
            item->itemWidth = Scale(230);
            item->itemHeight = Scale(34);
            return TRUE;
        }
        if (item && item->CtlID == kDevice) {
            item->itemHeight = Scale(30);
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
        if (!item) break;
        if (item->CtlType == ODT_MENU) PaintMenuItem(item);
        else if (item->CtlID == kDevice) PaintCombo(item);
        else PaintButton(item);
        return TRUE;
    }
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wparam);
        CreateUiFonts();
        LayoutControls();
        const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        SetExpanded(g_expanded);
        InvalidateRect(window, nullptr, TRUE);
        return 0;
    }
    case WM_POWERBROADCAST:
        if (wparam == PBT_APMSUSPEND) {
            LogEvent("power_suspend");
            g_systemSuspended = true;
            g_suspendedAwakeTime = AwakeTime();
            if (g_worker) g_worker->Suspend();
            if (g_keepAlive) g_keepAlive->Suspend();
            if (g_activity) g_activity->Configure(g_config.endpointId, false, g_config.levelPercent);
        }
        if (wparam == PBT_POWERSETTINGCHANGE && lparam) {
            const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lparam);
            if (IsEqualGUID(setting->PowerSetting, GUID_SESSION_DISPLAY_STATUS) && setting->DataLength == sizeof(DWORD)) {
                DWORD state = 0;
                std::memcpy(&state, setting->Data, sizeof(state));
                LogEvent("display_state", "value=" + std::to_string(state));
                if (g_worker) g_worker->SetDisplayState(state);
            }
        }
        if (wparam == PBT_APMRESUMEAUTOMATIC) {
            LogEvent("power_resume");
            ResumeAudio();
        }
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        if (wparam == WTS_SESSION_LOCK || wparam == WTS_SESSION_UNLOCK) {
            const bool locked = wparam == WTS_SESSION_LOCK;
            LogEvent(locked ? "session_lock" : "session_unlock");
            if (g_worker) g_worker->SetSessionLocked(locked);
        }
        return 0;
    case WM_CREATE:
        g_window = window;
        BuildWindow();
        AddTrayIcon();
        g_displayNotification = RegisterPowerSettingNotification(window, &GUID_SESSION_DISPLAY_STATUS, DEVICE_NOTIFY_WINDOW_HANDLE);
        if (!g_displayNotification) LogEvent("screen_notifications_unavailable", "error=" + std::to_string(GetLastError()));
        g_sessionNotifications = WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION) != FALSE;
        if (!g_sessionNotifications) LogEvent("session_notifications_unavailable",
                                             "error=" + std::to_string(GetLastError()));
        SetTimer(window, kTimerId, 1000, nullptr);
        return 0;
    case WM_TIMER:
        if (wparam != kTimerId) return 0;
        // Windows announced a suspension that did not happen, or its end was
        // not reported. Fifteen seconds awake are proof enough.
        if (g_systemSuspended && AwakeTime() - g_suspendedAwakeTime >= 150000000ULL) {
            LogEvent("resume_watchdog");
            ResumeAudio();
        }
        UpdateStatus();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case kRefresh: RefreshEndpoints(); return 0;
        case kEnabled: ToggleEnabled(); return 0;
        case kStartup:
            g_uiStartup = !g_uiStartup;
            InvalidateRect(GetDlgItem(window, kStartup), nullptr, TRUE);
            return 0;
        case kKeepAlive:
            g_uiKeepAlive = !g_uiKeepAlive;
            InvalidateRect(GetDlgItem(window, kKeepAlive), nullptr, TRUE);
            return 0;
        case kAdvanced: SetExpanded(!g_expanded); return 0;
        case kSave: SaveFromWindow(); UpdateStatus(); return 0;
        case kTest: if (SaveFromWindow(true)) g_worker->Test(PulseWorker::TestKind::Pulse); return 0;
        case kTone: if (SaveFromWindow(true)) g_worker->Test(PulseWorker::TestKind::Tone); return 0;
        case kMenuOpen: ShowSettings(); return 0;
        case kMenuToggle: ToggleEnabled(); return 0;
        case kMenuTest:
            if (g_config.endpointId.empty()) ShowSettings();
            else g_worker->Test(PulseWorker::TestKind::Pulse);
            return 0;
        case kMenuTone:
            if (g_config.endpointId.empty()) ShowSettings();
            else g_worker->Test(PulseWorker::TestKind::Tone);
            return 0;
        case kIncident:
        case kMenuIncident: ReportIncident(); return 0;
        case kMenuDiagnostics: ToggleDiagnostics(); return 0;
        case kMenuLog: {
            const auto folder = DiagnosticsDirectory();
            CreateDirectoryW(folder.c_str(), nullptr);
            ShellExecuteW(window, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        case kMenuExit: DestroyWindow(window); return 0;
        }
        break;
    case kTrayMessage:
        if (LOWORD(lparam) == WM_CONTEXTMENU || LOWORD(lparam) == NIN_KEYSELECT) {
            ShowTrayMenu();
            return 0;
        }
        if (LOWORD(lparam) == NIN_SELECT || LOWORD(lparam) == WM_LBUTTONDBLCLK) {
            ShowSettings();
            return 0;
        }
        return 0;
    case WM_CLOSE:
        ShowWindow(window, SW_HIDE);
        return 0;
    case WM_DESTROY:
        if (g_sessionNotifications) WTSUnRegisterSessionNotification(window);
        if (g_displayNotification) UnregisterPowerSettingNotification(g_displayNotification);
        LogEvent("app_exit");
        KillTimer(window, kTimerId);
        if (g_worker) g_worker->Stop();
        g_keepAlive.reset();
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    DisablePowerThrottling();
    int helperExit = 0;
    if (RunAudioHelperIfRequested(commandLine, helperExit)) return helperExit;
    HANDLE instanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\KRKWakeupSingleInstance");
    if (!instanceMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"KRK Wakeup ya está en ejecución.", L"KRK Wakeup",
                    MB_OK | MB_ICONINFORMATION);
        if (instanceMutex) CloseHandle(instanceMutex);
        return 0;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) {
        CloseHandle(instanceMutex);
        return 1;
    }
    if (!InitSettingsPath()) {
        MessageBoxW(nullptr, L"No se pudo abrir la carpeta de configuración.",
                    L"KRK Wakeup", MB_OK | MB_ICONERROR);
        CoUninitialize();
        CloseHandle(instanceMutex);
        return 1;
    }
    LoadConfig();
    InitDiagnostics(g_settingsPath);
    const bool diagnosticsInitFailed = !SetDiagnosticsEnabled(g_config.diagnostics);
    if (diagnosticsInitFailed) g_config.diagnostics = false;
    LogEvent("app_start", "version=" KRK_WAKEUP_VERSION);
    // Keep the migrated value, so that choosing 0 % from now on is respected.
    if (!g_config.endpointId.empty() && ReadNumber(L"SettingsVersion", 0, 0, 1000) < kSettingsVersion)
        LogEvent("settings_migrated", "saved=" + std::to_string(SaveConfig()));
    if (g_config.startup) SetStartup(true);
    g_dpi = GetDpiForSystem();
    CreateUiFonts();
    g_brushBackground = CreateSolidBrush(RGB(0, 0, 0));
    g_brushPanel = CreateSolidBrush(RGB(17, 20, 21));
    g_brushInput = CreateSolidBrush(RGB(19, 22, 23));
    g_activity = std::make_unique<AudioActivityMonitor>();
    g_activity->Configure(g_config.endpointId, !g_config.endpointId.empty(), g_config.levelPercent);
    g_worker = std::make_unique<PulseWorker>(g_config, [] { return g_activity->Snapshot(); });
    g_keepAlive = std::make_unique<KeepAliveStream>();
    ApplyKeepAlive();
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_icon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    if (!g_icon) g_icon = LoadIconW(nullptr, IDI_APPLICATION);
    WNDCLASSW klass = {};
    klass.lpfnWndProc = WindowProcedure;
    klass.hInstance = instance;
    klass.lpszClassName = kClassName;
    klass.hIcon = g_icon;
    klass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    klass.hbrBackground = g_brushBackground;
    if (!RegisterClassW(&klass)) {
        g_worker.reset();
        g_keepAlive.reset();
        g_activity.reset();
        CoUninitialize();
        CloseHandle(instanceMutex);
        return 1;
    }
    constexpr DWORD windowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds = {0, 0, Scale(kClientWidth), Scale(kClientCompactHeight)};
    AdjustWindowRectExForDpi(&bounds, windowStyle, FALSE, 0, g_dpi);
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    HWND window = CreateWindowExW(0, kClassName, L"KRK Wakeup",
                                  windowStyle,
                                  (GetSystemMetrics(SM_CXSCREEN) - width) / 2,
                                  (GetSystemMetrics(SM_CYSCREEN) - height) / 2,
                                  width, height,
                                  nullptr, nullptr, instance, nullptr);
    if (!window) {
        g_worker.reset();
        g_keepAlive.reset();
        g_activity.reset();
        CoUninitialize();
        CloseHandle(instanceMutex);
        return 1;
    }
    BOOL darkTitle = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE,
                          &darkTitle, sizeof(darkTitle));
    COLORREF caption = RGB(0, 0, 0);
    DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR,
                          &caption, sizeof(caption));
    RefreshEndpoints();
    if (diagnosticsInitFailed)
        MessageBoxW(window, L"No se pudo crear el registro de diagnóstico. Revisa el acceso a la carpeta de ajustes.",
                    L"KRK Wakeup", MB_OK | MB_ICONWARNING);
    if (g_config.endpointId.empty()) ShowSettings();
    UpdateStatus();
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    g_worker.reset();
    g_keepAlive.reset();
    g_activity.reset();
    CoUninitialize();
    CloseHandle(instanceMutex);
    return static_cast<int>(message.wParam);
}
