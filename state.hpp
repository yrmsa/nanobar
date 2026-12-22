#pragma once
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>
#include <mutex>

constexpr UINT WM_LAUNCHER_WINDOWS_UPDATED = WM_USER + 101;

struct Workspace {
    std::wstring name;
    std::wstring displayName;
    int monitorX = 0; // Left X coordinate of the monitor this workspace belongs to
    bool hasFocus = false;
    bool isDisplayed = false;
};

struct BindingMode {
    std::wstring name;
    std::wstring displayName;
};

struct GlazeWindow {
    std::string id;
    std::wstring title;
};

struct AppState {
    std::vector<Workspace> workspaces;
    std::vector<BindingMode> bindingModes;
    std::vector<GlazeWindow> windows;
    bool isPaused = false;
    bool isHorizontal = true;

    bool hasMedia = false;
    bool isPlaying = false;
    std::wstring trackText;

    std::wstring netIcon = L"\uF1EB";
    std::wstring ssid;
    int ramPercent = 0;
    int cpuPercent = 0;
    int gpuPercent = 0;
    bool hasBattery = false;
    bool isCharging = false;
    int batteryPercent = 0;
    std::wstring weatherIcon = L"\uF185";
    int weatherTempC = 0;
    bool hasWeather = false;
};

extern std::mutex g_stateMutex;
extern AppState g_state;
extern std::vector<HWND> g_hwnds;

void InvalidateAllBars();
void StartGlazeWmThread();
void SendGlazeWmCommand(const std::string& cmd);
void StartMediaThread();
void MediaAction(int action);
void StartSysInfoThread();

void InitLauncher(HINSTANCE hInst, HWND mgrHwnd);
void ToggleLauncher();
void OnLauncherClipboardUpdate();
void OnLauncherWindowsUpdated();
