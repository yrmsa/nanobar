#include "state.hpp"
#include <winhttp.h>
#include <thread>

#pragma comment(lib, "winhttp.lib")

static HINTERNET g_hWebSocket = NULL;

static std::wstring ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, NULL, 0);
    if (len <= 1) return L"";

    std::wstring w(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), len);
    w.resize(len - 1);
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

static int ExtractInt(const std::string& obj, const std::string& key) {
    std::string pattern = "\"" + key + "\":";
    size_t pos = obj.find(pattern);
    if (pos == std::string::npos) return 0;
    pos += pattern.length();
    try { return std::stoi(obj.substr(pos)); } catch (...) { return 0; }
}

static bool ExtractBool(const std::string& obj, const std::string& key) {
    std::string pattern = "\"" + key + "\":";
    size_t pos = obj.find(pattern);
    if (pos == std::string::npos) return false;
    pos += pattern.length();
    while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t' || obj[pos] == '\r' || obj[pos] == '\n')) {
        ++pos;
    }
    return obj.compare(pos, 4, "true") == 0;
}

static std::string StripChildrenArray(const std::string& obj) {
    size_t pos = obj.find("\"children\":");
    if (pos == std::string::npos) return obj;

    size_t bracketStart = obj.find('[', pos);
    if (bracketStart == std::string::npos) return obj.substr(0, pos);

    int depth = 0;
    bool inString = false;
    size_t i = bracketStart;

    for (; i < obj.size(); ++i) {
        char c = obj[i];
        if (inString) {
            if (c == '\\') {
                ++i; // Skip escaped character (\" or \\)
            } else if (c == '"') {
                inString = false;
            }
        } else {
            if (c == '"') {
                inString = true;
            } else if (c == '[') {
                ++depth;
            } else if (c == ']') {
                --depth;
                if (depth == 0) break;
            }
        }
    }

    if (i < obj.size()) {
        return obj.substr(0, pos) + obj.substr(i + 1);
    }
    return obj.substr(0, pos);
}

static void ParseMonitorsAndWorkspaces(const std::string& json) {
    std::vector<Workspace> list;
    size_t monPos = json.find("\"monitors\":[");
    if (monPos == std::string::npos) return;

    bool foundMonitor = false;
    while ((monPos = json.find("\"type\":\"monitor\"", monPos)) != std::string::npos) {
        foundMonitor = true;
        size_t nextMon = json.find("\"type\":\"monitor\"", monPos + 16);
        std::string monChunk = json.substr(monPos, nextMon == std::string::npos ? std::string::npos : nextMon - monPos);

        std::string monHeader = StripChildrenArray(monChunk);
        int monX = ExtractInt(monHeader, "x");

        size_t wsPos = 0;
        while ((wsPos = monChunk.find("\"type\":\"workspace\"", wsPos)) != std::string::npos) {
            size_t nextWs = monChunk.find("\"type\":\"workspace\"", wsPos + 18);
            std::string wsChunk = monChunk.substr(wsPos, nextWs == std::string::npos ? std::string::npos : nextWs - wsPos);

            std::string wsHeader = StripChildrenArray(wsChunk);

            Workspace ws;
            ws.name = ToWide(ExtractString(wsHeader, "name"));
            std::string disp = ExtractString(wsHeader, "displayName");
            ws.displayName = disp.empty() ? ws.name : ToWide(disp);
            ws.monitorX = monX;
            ws.hasFocus = ExtractBool(wsHeader, "hasFocus");
            ws.isDisplayed = ExtractBool(wsHeader, "isDisplayed");

            if (!ws.name.empty()) list.push_back(ws);
            wsPos += 18;
        }
        monPos += 16;
    }

    if (foundMonitor) {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        g_state.workspaces = std::move(list);
    }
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

static void ParseWindows(const std::string& json) {
    std::vector<GlazeWindow> list;
    size_t winPos = json.find("\"windows\":[");
    if (winPos == std::string::npos) return;

    while ((winPos = json.find("\"type\":\"window\"", winPos)) != std::string::npos) {
        size_t nextWin = json.find("\"type\":\"window\"", winPos + 15);
        std::string chunk = json.substr(winPos, nextWin == std::string::npos ? std::string::npos : nextWin - winPos);
        std::string header = StripChildrenArray(chunk);

        GlazeWindow w;
        w.id = ExtractString(header, "id");
        w.title = ToWide(ExtractString(header, "title"));
        if (!w.id.empty() && !w.title.empty()) {
            list.push_back(std::move(w));
        }
        winPos += 15;
    }

    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        g_state.windows = std::move(list);
    }

    HWND mgr = FindWindowW(L"NanoBarMgrClass", L"NanoBarMgr");
    if (mgr) PostMessageW(mgr, WM_LAUNCHER_WINDOWS_UPDATED, 0, 0);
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
                SendGlazeWmCommand("sub -e workspace_activated workspace_deactivated workspace_updated focus_changed tiling_direction_changed binding_modes_changed pause_changed");
                SendGlazeWmCommand("query monitors");
                SendGlazeWmCommand("query tiling-direction");
                SendGlazeWmCommand("query binding-modes");

                std::string msgBuffer;
                char buf[8192];
                DWORD bytesRead = 0;
                WINHTTP_WEB_SOCKET_BUFFER_TYPE bufType;

                while (WinHttpWebSocketReceive(g_hWebSocket, buf, sizeof(buf), &bytesRead, &bufType) == NO_ERROR) {
                    if (bufType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) break;
                    msgBuffer.append(buf, bytesRead);

                    if (bufType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
                        if (msgBuffer.find("\"messageType\":\"event_subscription\"") != std::string::npos ||
                            msgBuffer.find("\"eventType\"") != std::string::npos) {

                            if (msgBuffer.find("pause_changed") != std::string::npos) {
                                std::lock_guard<std::mutex> lock(g_stateMutex);
                                g_state.isPaused = (msgBuffer.find("\"isPaused\":true") != std::string::npos);
                            }

                            if (msgBuffer.find("workspace_activated") != std::string::npos) {
                                Sleep(50);
                            }

                            SendGlazeWmCommand("query monitors");
                            SendGlazeWmCommand("query tiling-direction");
                            SendGlazeWmCommand("query binding-modes");
                        } else if (msgBuffer.find("\"monitors\"") != std::string::npos) {
                            ParseMonitorsAndWorkspaces(msgBuffer);
                        } else if (msgBuffer.find("\"tilingDirection\"") != std::string::npos) {
                            std::lock_guard<std::mutex> lock(g_stateMutex);
                            g_state.isHorizontal = (msgBuffer.find("\"horizontal\"") != std::string::npos);
                        } else if (msgBuffer.find("\"bindingModes\"") != std::string::npos) {
                            ParseBindingModes(msgBuffer);
                        } else if (msgBuffer.find("\"isPaused\"") != std::string::npos) {
                            std::lock_guard<std::mutex> lock(g_stateMutex);
                            g_state.isPaused = (msgBuffer.find("\"isPaused\":true") != std::string::npos);
                        } else if (msgBuffer.find("\"windows\"") != std::string::npos) {
                            ParseWindows(msgBuffer);
                        }

                        InvalidateAllBars();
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
