#pragma once
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>
#include <mutex>

struct Workspace {
    std::wstring name;
    std::wstring displayName;
    bool hasFocus = false;
    bool isDisplayed = false;
    RECT bounds = {0, 0, 0, 0};
};

struct BindingMode {
    std::wstring name;
    std::wstring displayName;
    RECT bounds = {0, 0, 0, 0};
};

struct AppState {
    // GlazeWM
    std::vector<Workspace> workspaces;
    std::vector<BindingMode> bindingModes;
    bool isPaused = false;
    bool isHorizontal = true;

    // Spotify Media
    bool hasSpotify = false;
    bool isPlaying = false;
    std::wstring trackText;

    // System Info
    std::wstring netIcon = L"\uF1EB"; // Wi-Fi fallback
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

// Interactive Hitboxes for Mouse Clicks
struct Hitboxes {
    RECT pausedBtn = {0};
    RECT tilingBtn = {0};
    RECT mediaPrev = {0};
    RECT mediaPlay = {0};
    RECT mediaNext = {0};
};

extern std::mutex g_stateMutex;
extern AppState g_state;
extern Hitboxes g_hitboxes;
extern HWND g_hwnd;

// Thread entry points & actions
void StartGlazeWmThread();
void SendGlazeWmCommand(const std::string& cmd);

void StartMediaThread();
void MediaAction(int action); // 0 = prev, 1 = toggle, 2 = next

void StartSysInfoThread();
