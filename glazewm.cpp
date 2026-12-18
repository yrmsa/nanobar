#include "state.hpp"
#include <winhttp.h>
#include <thread>

#pragma comment(lib, "winhttp.lib")

static HINTERNET g_hWebSocket = NULL;

static std::wstring ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, NULL, 0);
    std::wstring w(len - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], len);
    return w;
}

static std::string ExtractString(const std::string& obj, const std::string& key) {
    std::string pattern = "\"" + key + "\":\"";
    size_t pos = obj.find(pattern);
    if (pos == std::string::npos) return "";
    pos += pattern.length();
    size_t end = obj.find("\"", pos);
    if (end == std::string::npos) return "";
    return obj.substr(pos, end - pos);
}

static void ParseWorkspaces(const std::string& json) {
    std::vector<Workspace> list;
    size_t pos = json.find("\"workspaces\":[");
    if (pos == std::string::npos) return;

    while ((pos = json.find("\"name\":\"", pos)) != std::string::npos) {
        size_t objEnd = json.find("}", pos);
        if (objEnd == std::string::npos) break;
        std::string chunk = json.substr(pos, objEnd - pos);

        Workspace ws;
        ws.name = ToWide(ExtractString(chunk, "name"));
        std::string disp = ExtractString(chunk, "displayName");
        ws.displayName = disp.empty() ? ws.name : ToWide(disp);
        ws.hasFocus = (chunk.find("\"hasFocus\":true") != std::string::npos);
        ws.isDisplayed = (chunk.find("\"isDisplayed\":true") != std::string::npos);

        if (!ws.name.empty()) list.push_back(ws);
        pos = objEnd;
    }

    std::lock_guard<std::mutex> lock(g_stateMutex);
    g_state.workspaces = std::move(list);
}

static void ParseBindingModes(const std::string& json) {
    std::vector<BindingMode> modes;
    size_t pos = json.find("\"bindingModes\":[");
    if (pos == std::string::npos) return;
    size_t arrEnd = json.find("]", pos);
    std::string arr = json.substr(pos, arrEnd - pos);

    size_t p = 0;
    while ((p = arr.find("\"name\":\"", p)) != std::string::npos) {
        size_t objEnd = arr.find("}", p);
        std::string chunk = arr.substr(p, objEnd - p);
        BindingMode bm;
        bm.name = ToWide(ExtractString(chunk, "name"));
        std::string disp = ExtractString(chunk, "displayName");
        bm.displayName = disp.empty() ? bm.name : ToWide(disp);
        modes.push_back(bm);
        p = objEnd;
    }

    std::lock_guard<std::mutex> lock(g_stateMutex);
    g_state.bindingModes = std::move(modes);
}

void SendGlazeWmCommand(const std::string& cmd) {
    if (g_hWebSocket) {
        WinHttpWebSocketSend(g_hWebSocket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                             (PVOID)cmd.c_str(), (DWORD)cmd.size());
    }
}

static void GlazeWmWorker() {
    while (true) {
        HINTERNET hSession = WinHttpOpen(L"NanoBar/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        HINTERNET hConnect = WinHttpConnect(hSession, L"127.0.0.1", 6123, 0);
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", L"/", NULL, NULL, NULL, 0);

        WinHttpSetOption(hRequest, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, NULL)) {

            g_hWebSocket = WinHttpWebSocketCompleteUpgrade(hRequest, 0);
            WinHttpCloseHandle(hRequest);

            if (g_hWebSocket) {
                SendGlazeWmCommand("sub -e workspace_activated workspace_deactivated focus_changed tiling_direction_changed binding_modes_changed pause_changed");
                SendGlazeWmCommand("query workspaces");
                SendGlazeWmCommand("query tiling-direction");
                SendGlazeWmCommand("query binding-modes");

                std::string msgBuffer;
                char buf[4096];
                DWORD bytesRead = 0;
                WINHTTP_WEB_SOCKET_BUFFER_TYPE bufType;

                while (WinHttpWebSocketReceive(g_hWebSocket, buf, sizeof(buf), &bytesRead, &bufType) == NO_ERROR) {
                    if (bufType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) break;
                    msgBuffer.append(buf, bytesRead);

                    if (bufType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
                        if (msgBuffer.find("\"workspaces\"") != std::string::npos) {
                            ParseWorkspaces(msgBuffer);
                        } else if (msgBuffer.find("\"tilingDirection\"") != std::string::npos) {
                            std::lock_guard<std::mutex> lock(g_stateMutex);
                            g_state.isHorizontal = (msgBuffer.find("\"horizontal\"") != std::string::npos);
                        } else if (msgBuffer.find("\"bindingModes\"") != std::string::npos) {
                            ParseBindingModes(msgBuffer);
                        } else if (msgBuffer.find("\"isPaused\"") != std::string::npos) {
                            std::lock_guard<std::mutex> lock(g_stateMutex);
                            g_state.isPaused = (msgBuffer.find("\"isPaused\":true") != std::string::npos);
                        } else if (msgBuffer.find("\"eventType\"") != std::string::npos) {
                            SendGlazeWmCommand("query workspaces");
                            SendGlazeWmCommand("query tiling-direction");
                            SendGlazeWmCommand("query binding-modes");
                        }
                        if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
                        msgBuffer.clear();
                    }
                }
                WinHttpCloseHandle(g_hWebSocket);
                g_hWebSocket = NULL;
            }
        } else {
            WinHttpCloseHandle(hRequest);
        }
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        Sleep(2000);
    }
}

void StartGlazeWmThread() {
    std::thread(GlazeWmWorker).detach();
}
