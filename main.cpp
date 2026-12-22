#include "state.hpp"
#include <algorithm>
#include <cstdio>
#include <shellapi.h>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")

std::mutex g_stateMutex;
AppState g_state;
std::vector<HWND> g_hwnds;
static HINSTANCE g_hInst = NULL;

const int BAR_HEIGHT = 36;
const UINT WM_APPBAR_CALLBACK = WM_USER + 100;

// Tokyo Night palette, matching zebar-reference/styles.css.
const COLORREF COL_BG          = RGB(13, 14, 22);
const COLORREF COL_SURFACE     = RGB(34, 37, 55); // #414868 at 40% over COL_BG
const COLORREF COL_ACCENT      = RGB(122, 162, 247);
const COLORREF COL_PAUSED      = RGB(247, 118, 142);
const COLORREF COL_HIGH        = RGB(247, 118, 142);
const COLORREF COL_GREEN       = RGB(158, 206, 106);
const COLORREF COL_TEXT        = RGB(169, 177, 214);
const COLORREF COL_DARK_TEXT   = RGB(13, 14, 22);

struct ClickTarget {
	RECT bounds;
	std::string command;
	int mediaAction = -1;
};

struct BarWindowData {
	int monitorX = 0;
	bool isAppBar = false;
	std::vector<ClickTarget> clickTargets;
};

static float g_scrollOffset = 0.0f;
static std::wstring g_lastTrack;

void InvalidateAllBars() {
	for (HWND h : g_hwnds) {
		if (IsWindow(h)) InvalidateRect(h, NULL, FALSE);
	}
}

static void DrawPill(HDC hdc, RECT r, COLORREF bg, int radius = 6) {
	HBRUSH brush = CreateSolidBrush(bg);
	HBRUSH oldB = (HBRUSH)SelectObject(hdc, brush);
	HPEN oldP = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
	RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
	SelectObject(hdc, oldB);
	SelectObject(hdc, oldP);
	DeleteObject(brush);
}

static int MeasureText(HDC hdc, const std::wstring& txt) {
	SIZE sz;
	GetTextExtentPoint32W(hdc, txt.c_str(), (int)txt.length(), &sz);
	return sz.cx;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	BarWindowData* data = reinterpret_cast<BarWindowData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

	switch (msg) {
	case WM_NCCREATE: {
		CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
		return TRUE;
	}

	case WM_DESTROY: {
		if (data && data->isAppBar) {
			APPBARDATA abd = {};
			abd.cbSize = sizeof(APPBARDATA);
			abd.hWnd = hwnd;
			SHAppBarMessage(ABM_REMOVE, &abd);
			data->isAppBar = false;
		}
		return 0;
	}

	case WM_NCDESTROY:
		delete data;
		return 0;

	case WM_LBUTTONDOWN: {
		if (!data) return 0;
		POINT pt = { LOWORD(lParam), HIWORD(lParam) };
		for (const auto& t : data->clickTargets) {
			if (PtInRect(&t.bounds, pt)) {
				if (t.mediaAction >= 0) MediaAction(t.mediaAction);
				else if (!t.command.empty()) SendGlazeWmCommand(t.command);
				return 0;
			}
		}
		return 0;
	}

	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC hdc = BeginPaint(hwnd, &ps);
		RECT client;
		GetClientRect(hwnd, &client);

		HDC memDC = CreateCompatibleDC(hdc);
		HBITMAP memBmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
		HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);

		HBRUSH bgBrush = CreateSolidBrush(COL_BG);
		FillRect(memDC, &client, bgBrush);
		DeleteObject(bgBrush);

		HFONT font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
		                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                         CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"JetBrainsMono NF");
		HFONT oldFont = (HFONT)SelectObject(memDC, font);
		SetBkMode(memDC, TRANSPARENT);

		if (data) data->clickTargets.clear();
		std::lock_guard<std::mutex> lock(g_stateMutex);

		// ================= LEFT SECTION (Monitor-Specific Workspaces) =================
		int leftX = client.left + 12;

		int myMonX = data ? data->monitorX : 0;
		bool hasReportedFocus = false;
		for (const auto& ws : g_state.workspaces) {
			if (ws.hasFocus) {
				hasReportedFocus = true;
				break;
			}
		}

		// Some GlazeWM versions do not include hasFocus in query monitors.
		// In that case, use the monitor containing the foreground window and
		// highlight only its displayed workspace.
		int focusedMonitorX = myMonX;
		HWND foreground = GetForegroundWindow();
		HMONITOR focusedMonitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
		MONITORINFO focusedInfo = { sizeof(focusedInfo) };
		if (focusedMonitor && GetMonitorInfoW(focusedMonitor, &focusedInfo)) {
			focusedMonitorX = focusedInfo.rcMonitor.left;
		}

		bool hasMatchedAny = false;
		for (const auto& ws : g_state.workspaces) {
			if (ws.monitorX == myMonX) {
				hasMatchedAny = true;
				break;
			}
		}

		for (const auto& ws : g_state.workspaces) {
			if (hasMatchedAny && ws.monitorX != myMonX) continue;

			int w = MeasureText(memDC, ws.displayName) + 16;
			RECT pill = { leftX, 4, leftX + w, BAR_HEIGHT - 4 };

			bool isFocused = hasReportedFocus
			                 ? ws.hasFocus
			                 : (ws.isDisplayed && ws.monitorX == focusedMonitorX);
			if (isFocused) {
				DrawPill(memDC, pill, COL_ACCENT);
			} else if (ws.isDisplayed) {
				DrawPill(memDC, pill, COL_SURFACE);
			}
			SetTextColor(memDC, isFocused ? COL_DARK_TEXT : COL_TEXT);
			DrawTextW(memDC, ws.displayName.c_str(), -1, &pill, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

			if (data) {
				std::string n(ws.name.begin(), ws.name.end());
				data->clickTargets.push_back({ pill, "command focus --workspace " + n, -1 });
			}
			leftX += w + 4;
		}

		if (g_state.hasMedia) {
			// Keep media beside the workspaces, but reserve the center section.
			int mediaEnd = client.right / 2 - 20;
			int buttonSpace = 3 * 34;
			int boxW = (std::min)(180, (std::max)(0, mediaEnd - leftX - buttonSpace));
			if (boxW > 0) {
				if (g_state.trackText != g_lastTrack) {
					g_lastTrack = g_state.trackText;
					g_scrollOffset = 0.0f;
				}

				RECT scrollBox = { leftX, 4, leftX + boxW, BAR_HEIGHT - 4 };
				int textW = MeasureText(memDC, g_state.trackText);
				HRGN clipRgn = CreateRectRgnIndirect(&scrollBox);
				SelectClipRgn(memDC, clipRgn);
				SetTextColor(memDC, COL_TEXT);

				if (textW <= boxW) {
					DrawTextW(memDC, g_state.trackText.c_str(), -1, &scrollBox,
					          DT_LEFT | DT_VCENTER | DT_SINGLELINE);
				} else {
					int totalSpan = textW + 40;
					int offset = (int)g_scrollOffset % totalSpan;
					RECT r1 = { scrollBox.left - offset, scrollBox.top,
					            scrollBox.left - offset + textW, scrollBox.bottom
					          };
					RECT r2 = { r1.right + 40, scrollBox.top,
					            r1.right + 40 + textW, scrollBox.bottom
					          };
					DrawTextW(memDC, g_state.trackText.c_str(), -1, &r1,
					          DT_LEFT | DT_VCENTER | DT_SINGLELINE);
					DrawTextW(memDC, g_state.trackText.c_str(), -1, &r2,
					          DT_LEFT | DT_VCENTER | DT_SINGLELINE);
				}
				SelectClipRgn(memDC, NULL);
				DeleteObject(clipRgn);
				leftX += boxW + 8;

				RECT prevR = { leftX, 4, leftX + 24, BAR_HEIGHT - 4 };
				RECT playR = { leftX + 28, 4, leftX + 52, BAR_HEIGHT - 4 };
				RECT nextR = { leftX + 56, 4, leftX + 80, BAR_HEIGHT - 4 };
				SetTextColor(memDC, COL_TEXT);
				DrawTextW(memDC, L"\uF048", -1, &prevR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
				DrawTextW(memDC, g_state.isPlaying ? L"\uF04C" : L"\uF04B", -1,
				          &playR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
				DrawTextW(memDC, L"\uF051", -1, &nextR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
				if (data) {
					data->clickTargets.push_back({ prevR, "", 0 });
					data->clickTargets.push_back({ playR, "", 1 });
					data->clickTargets.push_back({ nextR, "", 2 });
				}
			}
		}

		// ================= CENTER SECTION =================
		SYSTEMTIME st;
		GetLocalTime(&st);
		wchar_t dateBuf[64], timeBuf[64], centerBuf[128];
		GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd d MMM", dateBuf, 64, NULL);
		GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, timeBuf, 64);
		swprintf_s(centerBuf, L"%s %s", dateBuf, timeBuf);

		SetTextColor(memDC, COL_TEXT);
		DrawTextW(memDC, centerBuf, -1, &client, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

		// ================= RIGHT SECTION =================
		int rightX = client.right - 12;
		auto drawRightItem = [&](const std::wstring& txt, COLORREF col, COLORREF bg = 0, bool hasBg = false) -> RECT {
			int w = MeasureText(memDC, txt) + (hasBg ? 16 : 6);
			RECT r = { rightX - w, 4, rightX, BAR_HEIGHT - 4 };
			if (hasBg) DrawPill(memDC, r, bg);
			SetTextColor(memDC, col);
			DrawTextW(memDC, txt.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			rightX -= (w + 20);
			return r;
		};

		if (g_state.hasWeather) {
			wchar_t wBuf[32];
			swprintf_s(wBuf, L"%s %d\u00B0C", g_state.weatherIcon.c_str(), g_state.weatherTempC);
			drawRightItem(wBuf, COL_TEXT);
		}

		if (g_state.hasBattery) {
			const wchar_t* batIcon = L"\uF240";
			if (g_state.batteryPercent <= 20) batIcon = L"\uF244";
			else if (g_state.batteryPercent <= 40) batIcon = L"\uF243";
			else if (g_state.batteryPercent <= 70) batIcon = L"\uF242";
			else if (g_state.batteryPercent <= 90) batIcon = L"\uF241";

			wchar_t bBuf[32];
			if (g_state.isCharging)
				swprintf_s(bBuf, L"\uF1E6 %s %d%%", batIcon, g_state.batteryPercent);
			else
				swprintf_s(bBuf, L"%s %d%%", batIcon, g_state.batteryPercent);
			drawRightItem(bBuf, COL_TEXT);
		}

		wchar_t gpuBuf[32];
		swprintf_s(gpuBuf, L"\uF2DB %d%%", g_state.gpuPercent);
		drawRightItem(gpuBuf, g_state.gpuPercent > 85 ? COL_HIGH : COL_TEXT);

		wchar_t cpuBuf[32];
		swprintf_s(cpuBuf, L"\uF4BC %d%%", g_state.cpuPercent);
		drawRightItem(cpuBuf, g_state.cpuPercent > 85 ? COL_HIGH : COL_TEXT);

		wchar_t ramBuf[32];
		swprintf_s(ramBuf, L"\uE266 %d%%", g_state.ramPercent);
		drawRightItem(ramBuf, COL_TEXT);

		std::wstring netStr = g_state.netIcon;
		if (!g_state.ssid.empty()) netStr += L" " + g_state.ssid;
		drawRightItem(netStr, COL_TEXT);

		RECT tilingR = drawRightItem(g_state.isHorizontal ? L"\uF07E" : L"\uF07D", COL_TEXT, COL_SURFACE, true);
		if (data) data->clickTargets.push_back({ tilingR, "command toggle-tiling-direction", -1 });
		for (const auto& bm : g_state.bindingModes) {
			RECT bmR = drawRightItem(bm.displayName, COL_DARK_TEXT, COL_ACCENT, true);
			if (data) {
				std::string n(bm.name.begin(), bm.name.end());
				data->clickTargets.push_back({ bmR, "command wm-disable-binding-mode --name " + n, -1 });
			}
		}
		if (g_state.isPaused) {
			RECT pauseR = drawRightItem(L"PAUSED", COL_DARK_TEXT, COL_PAUSED, true);
			if (data) data->clickTargets.push_back({ pauseR, "command wm-toggle-pause", -1 });
		}
		BitBlt(hdc, 0, 0, client.right, client.bottom, memDC, 0, 0, SRCCOPY);
		SelectObject(memDC, oldFont);
		DeleteObject(font);
		SelectObject(memDC, oldBmp);
		DeleteObject(memBmp);
		DeleteDC(memDC);
		EndPaint(hwnd, &ps);
		return 0;
	}
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}
static BOOL CALLBACK MonitorEnumProc(HMONITOR, HDC, LPRECT lprcMonitor, LPARAM) {
	int x = lprcMonitor->left;
	int y = lprcMonitor->top;
	int width = lprcMonitor->right - lprcMonitor->left;
	// Adjust per-monitor bottom gap here:
	// e.g., 8px under the bar on laptop (width <= 1920), 10px on larger external monitor
	int bottomMargin = (width > 1920) ? 10 : 8;
	int reserveHeight = BAR_HEIGHT + bottomMargin;
	BarWindowData* data = new BarWindowData{ x, false, {} };
	HWND hwnd = CreateWindowExW(
	                WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
	                L"NanoBarClass", L"NanoBar",
	                WS_POPUP | WS_VISIBLE,
	                x, y, width, BAR_HEIGHT,
	                NULL, NULL, g_hInst, data
	            );
	if (hwnd) {
		APPBARDATA abd = {};
		abd.cbSize = sizeof(APPBARDATA);
		abd.hWnd = hwnd;
		abd.uCallbackMessage = WM_APPBAR_CALLBACK;
		SHAppBarMessage(ABM_NEW, &abd);
		data->isAppBar = true;
		abd.uEdge = ABE_TOP;
		abd.rc = *lprcMonitor;
		abd.rc.bottom = y + reserveHeight;
		SHAppBarMessage(ABM_QUERYPOS, &abd);
		abd.rc.bottom = abd.rc.top + reserveHeight;
		SHAppBarMessage(ABM_SETPOS, &abd);
		// Keep the visible bar strictly BAR_HEIGHT (36px); the rest is reserved gap
		SetWindowPos(hwnd, HWND_TOPMOST,
		             abd.rc.left, abd.rc.top,
		             abd.rc.right - abd.rc.left, BAR_HEIGHT,
		             SWP_NOACTIVATE | SWP_SHOWWINDOW);
		g_hwnds.push_back(hwnd);
	}
	return TRUE;
}
static void RebuildBars() {
	for (HWND h : g_hwnds) {
		if (IsWindow(h)) DestroyWindow(h);
	}
	g_hwnds.clear();
	EnumDisplayMonitors(NULL, NULL, MonitorEnumProc, 0);
}
LRESULT CALLBACK ManagerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	if (msg == WM_TIMER) {
		g_scrollOffset += 50.0f * 0.033f;
		InvalidateAllBars();
		return 0;
	} else if (msg == WM_HOTKEY && wParam == 1) {
		ToggleLauncher();
		return 0;
	} else if (msg == WM_CLIPBOARDUPDATE) {
		OnLauncherClipboardUpdate();
		return 0;
	} else if (msg == WM_LAUNCHER_WINDOWS_UPDATED) {
		OnLauncherWindowsUpdated();
		return 0;
	} else if (msg == WM_DISPLAYCHANGE) {
		RebuildBars();
		SendGlazeWmCommand("query monitors");
		return 0;
	} else if (msg == WM_DESTROY) {
		RemoveClipboardFormatListener(hwnd);
		UnregisterHotKey(hwnd, 1);
		RebuildBars(); // Ensures ABM_REMOVE runs for all bars on exit
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
	g_hInst = hInstance;
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	WNDCLASSW wc = {};
	wc.lpfnWndProc = WndProc;
	wc.hInstance = hInstance;
	wc.lpszClassName = L"NanoBarClass";
	wc.hCursor = LoadCursor(NULL, IDC_HAND);
	RegisterClassW(&wc);
	WNDCLASSW mgrWc = {};
	mgrWc.lpfnWndProc = ManagerWndProc;
	mgrWc.hInstance = hInstance;
	mgrWc.lpszClassName = L"NanoBarMgrClass";
	RegisterClassW(&mgrWc);
	HWND mgrHwnd = CreateWindowExW(0, L"NanoBarMgrClass", L"NanoBarMgr", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, hInstance, NULL);
	SetTimer(mgrHwnd, 1, 33, NULL);
	InitLauncher(hInstance, mgrHwnd);
	RegisterHotKey(mgrHwnd, 1, MOD_ALT, VK_SPACE);
	AddClipboardFormatListener(mgrHwnd);
	RebuildBars();
	StartGlazeWmThread();
	StartMediaThread();
	StartSysInfoThread();
	MSG msg;
	while (GetMessageW(&msg, NULL, 0, 0)) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return 0;
}