#include "state.hpp"
#include <winsock2.h>
#include <iphlpapi.h>
#include <wlanapi.h>
#include <pdh.h>
#include <winhttp.h>
#include <thread>
#include <cstdio>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "wlanapi.lib")
#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "ws2_32.lib")

// --- CPU Calculation ---
static ULONGLONG FileTimeToULL(const FILETIME& ft) {
    return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

static int GetCpuUsage() {
    static ULONGLONG prevIdle = 0, prevKernel = 0, prevUser = 0;
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return 0;

    ULONGLONG id = FileTimeToULL(idle);
    ULONGLONG ke = FileTimeToULL(kernel);
    ULONGLONG us = FileTimeToULL(user);

    ULONGLONG sysDiff = (ke - prevKernel) + (us - prevUser);
    ULONGLONG idleDiff = id - prevIdle;

    prevIdle = id; prevKernel = ke; prevUser = us;
    if (sysDiff == 0) return 0;
    return (int)(((sysDiff - idleDiff) * 100) / sysDiff);
}

// --- Network & Wi-Fi SSID ---
static void UpdateNetwork(std::wstring& iconOut, std::wstring& ssidOut) {
    HANDLE hClient = NULL;
    DWORD curVer = 0;
    if (WlanOpenHandle(2, NULL, &curVer, &hClient) == ERROR_SUCCESS) {
        PWLAN_INTERFACE_INFO_LIST pIfList = NULL;
        if (WlanEnumInterfaces(hClient, NULL, &pIfList) == ERROR_SUCCESS) {
            for (DWORD i = 0; i < pIfList->dwNumberOfItems; i++) {
                if (pIfList->InterfaceInfo[i].isState == wlan_interface_state_connected) {
                    PWLAN_CONNECTION_ATTRIBUTES pAttr = NULL;
                    DWORD dataSize = sizeof(WLAN_CONNECTION_ATTRIBUTES);
                    WLAN_OPCODE_VALUE_TYPE opCode = wlan_opcode_value_type_invalid;

                    if (WlanQueryInterface(hClient, &pIfList->InterfaceInfo[i].InterfaceGuid,
                                           wlan_intf_opcode_current_connection, NULL, &dataSize,
                                           (PVOID*)&pAttr, &opCode) == ERROR_SUCCESS) {
                        DOT11_SSID& ssid = pAttr->wlanAssociationAttributes.dot11Ssid;
                        std::string s((char*)ssid.ucSSID, ssid.uSSIDLength);
                        ssidOut = std::wstring(s.begin(), s.end());

                        ULONG sig = pAttr->wlanAssociationAttributes.wlanSignalQuality;
                        if (sig >= 80) iconOut = L"\uF1EB";      // Wi-Fi full
                        else if (sig >= 50) iconOut = L"\uF1EB";
                        else iconOut = L"\uF1EB";

                        WlanFreeMemory(pAttr);
                        WlanFreeMemory(pIfList);
                        WlanCloseHandle(hClient, NULL);
                        return;
                    }
                }
            }
            WlanFreeMemory(pIfList);
        }
        WlanCloseHandle(hClient, NULL);
    }

    // Fallback if Ethernet or Disconnected
    ssidOut = L"";
    iconOut = L"\uF0E8"; // Ethernet icon
}

// --- Weather via Open-Meteo (Jakarta Coordinates: -6.20, 106.82) ---
static void FetchWeather() {
    HINTERNET hSession = WinHttpOpen(L"NanoBarWeather/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
    if (!hSession) return;
    HINTERNET hConnect = WinHttpConnect(hSession, L"https://open-meteo.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConnect) {
        HINTERNET hRequest = WinHttpOpenRequest(
            hConnect, L"GET",
            L"/v1/forecast?latitude=-6.20&longitude=106.82&current=temperature_2m,weather_code,is_day",
            NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);

        if (hRequest && WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, NULL)) {

            std::string body;
            DWORD size = 0;
            while (WinHttpQueryDataAvailable(hRequest, &size) && size > 0) {
                std::vector<char> buf(size);
                DWORD read = 0;
                WinHttpReadData(hRequest, buf.data(), size, &read);
                body.append(buf.data(), read);
            }

            size_t curPos = body.find("\"current\":{");
            if (curPos != std::string::npos) {
                std::string cur = body.substr(curPos);
                size_t tPos = cur.find("\"temperature_2m\":");
                size_t cPos = cur.find("\"weather_code\":");
                if (tPos != std::string::npos && cPos != std::string::npos) {
                    float temp = std::stof(cur.substr(tPos + 17));
                    int code = std::stoi(cur.substr(cPos + 15));

                    std::lock_guard<std::mutex> lock(g_stateMutex);
                    g_state.weatherTempC = (int)(temp + 0.5f);
                    g_state.hasWeather = true;
                    if (code == 0) g_state.weatherIcon = L"\uF185";      // Clear
                    else if (code <= 3) g_state.weatherIcon = L"\uF0C2"; // Cloudy
                    else if (code >= 95) g_state.weatherIcon = L"\uF0E7";// Thunder
                    else g_state.weatherIcon = L"\uF043";                // Rain
                }
            }
        }
        if (hRequest) WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
}

static void SysInfoWorker() {
    PDH_HQUERY gpuQuery = NULL;
    PDH_HCOUNTER gpuCounter = NULL;
    if (PdhOpenQueryW(NULL, 0, &gpuQuery) == ERROR_SUCCESS) {
        PdhAddEnglishCounterW(gpuQuery, L"\\GPU Engine(*)\\Utilization Percentage", 0, &gpuCounter);
        PdhCollectQueryData(gpuQuery);
    }

    int tick = 0;
    while (true) {
        // RAM
        MEMORYSTATUSEX mem = { sizeof(mem) };
        GlobalMemoryStatusEx(&mem);

        // CPU
        int cpu = GetCpuUsage();

        // GPU
        int gpu = 0;
        if (gpuQuery && PdhCollectQueryData(gpuQuery) == ERROR_SUCCESS) {
            PDH_FMT_COUNTERVALUE val;
            if (PdhGetFormattedCounterValue(gpuCounter, PDH_FMT_DOUBLE, NULL, &val) == ERROR_SUCCESS) {
                gpu = (int)(val.doubleValue + 0.5);
                if (gpu > 100) gpu = 100;
            }
        }

        // Battery
        SYSTEM_POWER_STATUS sps;
        GetSystemPowerStatus(&sps);

        // Network
        std::wstring netIcon, ssid;
        UpdateNetwork(netIcon, ssid);

        {
            std::lock_guard<std::mutex> lock(g_stateMutex);
            g_state.ramPercent = (int)mem.dwMemoryLoad;
            g_state.cpuPercent = cpu;
            g_state.gpuPercent = gpu;
            g_state.netIcon = netIcon;
            g_state.ssid = ssid;
            g_state.hasBattery = (sps.BatteryFlag != 128 && sps.BatteryLifePercent <= 100);
            g_state.isCharging = (sps.ACLineStatus == 1);
            g_state.batteryPercent = sps.BatteryLifePercent;
        }

        // Fetch weather every 15 minutes (900 seconds)
        if (tick % 900 == 0) {
            FetchWeather();
        }
        tick++;
        Sleep(1000);
    }
}

void StartSysInfoThread() {
    std::thread(SysInfoWorker).detach();
}
