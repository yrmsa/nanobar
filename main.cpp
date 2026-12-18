#include "state.hpp"
#include <cstdio>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

std::mutex g_stateMutex;
AppState g_state;
Hitboxes g_hitboxes;
HWND g_hwnd = NULL;

const int BAR_HEIGHT = 32;

// Catppuccin Mocha-inspired palette matching typical Zebar configs
const COLORREF COL_BG          = RGB(24, 24, 37);
const COLORREF COL_SURFACE     = RGB(49, 50, 68);
const COLORREF COL_ACCENT      = RGB(137, 180, 250);
const COLORREF COL_PAUSED      = RGB(243, 139, 168);
const COLORREF COL_HIGH        = RGB(243, 139, 168);
const COLORREF COL_GREEN       = RGB(166, 227, 161);
const COLORREF COL_TEXT        = RGB(205, 214, 244);
const COLORREF COL_DARK_TEXT   = RGB(17, 17, 27);

// Marquee state
static float g_scrollOffset = 0.0f;
static std::wstring g_lastTrack;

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
	switch (msg) {
	case WM_CREATE:
		SetTimer(hwnd, 1, 33, NULL); // ~30 FPS for smooth Spotify marquee
		return 0;

	case WM_TIMER:
		g_scrollOffset += 50.0f * 0.033f; // 50px per second matching your CSS
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;

	case WM_LBUTTONDOWN: {
		POINT pt = { LOWORD(lParam), HIWORD(lParam) };
		std::lock_guard<std::mutex> lock(g_stateMutex);

		for (const auto& ws : g_state.workspaces) {
			if (PtInRect(&ws.bounds, pt)) {
				std::string n(ws.name.begin(), ws.name.end());
				SendGlazeWmCommand("command focus --workspace " + n);
				return 0;
			}
		}
		for (const auto& bm : g_state.bindingModes) {
			if (PtInRect(&bm.bounds, pt)) {
				std::string n(bm.name.begin(), bm.name.end());
				SendGlazeWmCommand("command wm-disable-binding-mode --name " + n);
				return 0;
			}
		}
		if (PtInRect(&g_hitboxes.pausedBtn, pt)) {
			SendGlazeWmCommand("command wm-toggle-pause");
		} else if (PtInRect(&g_hitboxes.tilingBtn, pt)) {
			SendGlazeWmCommand("command toggle-tiling-direction");
		} else if (PtInRect(&g_hitboxes.mediaPrev, pt)) {
			MediaAction(0);
		} else if (PtInRect(&g_hitboxes.mediaPlay, pt)) {
			MediaAction(1);
		} else if (PtInRect(&g_hitboxes.mediaNext, pt)) {
			MediaAction(2);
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

		// Change font name to your installed Nerd Font (e.g., L"JetBrainsMono Nerd Font")
		HFONT font = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
		                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"JetBrainsMono Nerd Font");
		HFONT oldFont = (HFONT)SelectObject(memDC, font);
		SetBkMode(memDC, TRANSPARENT);

		std::lock_guard<std::mutex> lock(g_stateMutex);

		// ================= LEFT SECTION =================
		int leftX = 12;
		SetTextColor(memDC, COL_ACCENT);
		RECT logoR = { leftX, 0, leftX + 20, BAR_HEIGHT };
		DrawTextW(memDC, L"\uF17A", -1, &logoR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		leftX += 26;

		for (auto& ws : g_state.workspaces) {
			int w = MeasureText(memDC, ws.displayName) + 16;
			RECT pill = { leftX, 5, leftX + w, BAR_HEIGHT - 5 };
			ws.bounds = pill;

			if (ws.hasFocus || ws.isDisplayed) {
				DrawPill(memDC, pill, ws.hasFocus ? COL_ACCENT : COL_SURFACE);
			}
			SetTextColor(memDC, ws.hasFocus ? COL_DARK_TEXT : COL_TEXT);
			DrawTextW(memDC, ws.displayName.c_str(), -1, &pill, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			leftX += w + 6;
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

		// ================= RIGHT SECTION (Drawn Right-to-Left) =================
		int rightX = client.right - 12;
		auto drawRightItem = [&](const std::wstring& txt, COLORREF col, COLORREF bg = 0, bool hasBg = false) -> RECT {
			int w = MeasureText(memDC, txt) + (hasBg ? 14 : 4);
			RECT r = { rightX - w, 5, rightX, BAR_HEIGHT - 5 };
			if (hasBg) DrawPill(memDC, r, bg);
			SetTextColor(memDC, col);
			DrawTextW(memDC, txt.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			rightX -= (w + 10);
			return r;
		};

		// 1. Weather
		if (g_state.hasWeather) {
			wchar_t wBuf[32];
			swprintf_s(wBuf, L"%s %d\u00B0C", g_state.weatherIcon.c_str(), g_state.weatherTempC);
			drawRightItem(wBuf, COL_TEXT);
		}

		// 2. Battery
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

		// 3. GPU (Usage only, no temperature)
		wchar_t gpuBuf[32];
		swprintf_s(gpuBuf, L"\uF2DB %d%%", g_state.gpuPercent);
		drawRightItem(gpuBuf, g_state.gpuPercent > 85 ? COL_HIGH : COL_TEXT);

		// 4. CPU (Usage only, no temperature)
		wchar_t cpuBuf[32];
		swprintf_s(cpuBuf, L"\uF4BC %d%%", g_state.cpuPercent);
		drawRightItem(cpuBuf, g_state.cpuPercent > 85 ? COL_HIGH : COL_TEXT);

		// 5. RAM
		wchar_t ramBuf[32];
		swprintf_s(ramBuf, L"\uE266 %d%%", g_state.ramPercent);
		drawRightItem(ramBuf, COL_TEXT);

		// 6. Network
		std::wstring netStr = g_state.netIcon;
		if (!g_state.ssid.empty()) netStr += L" " + g_state.ssid;
		drawRightItem(netStr, COL_TEXT);

		// 7. GlazeWM Tiling Direction, Binding Modes & Pause
		g_hitboxes.tilingBtn = drawRightItem(g_state.isHorizontal ? L"\uF07E" : L"\uF07D", COL_TEXT, COL_SURFACE, true);

		for (auto& bm : g_state.bindingModes) {
			bm.bounds = drawRightItem(bm.displayName, COL_DARK_TEXT, COL_ACCENT, true);
		}

		if (g_state.isPaused) {
			g_hitboxes.pausedBtn = drawRightItem(L"PAUSED", COL_DARK_TEXT, COL_PAUSED, true);
		} else {
			g_hitboxes.pausedBtn = {0};
		}

		// 8. Spotify Media Controls + Marquee
		if (g_state.hasSpotify) {
			g_hitboxes.mediaNext = drawRightItem(L"\uF051", COL_TEXT);
			g_hitboxes.mediaPlay = drawRightItem(g_state.isPlaying ? L"\uF04C" : L"\uF04B", COL_TEXT);
			g_hitboxes.mediaPrev = drawRightItem(L"\uF048", COL_TEXT);

			if (g_state.trackText != g_lastTrack) {
				g_lastTrack = g_state.trackText;
				g_scrollOffset = 0.0f;
			}

			int boxW = 140;
			RECT scrollBox = { rightX - boxW, 5, rightX, BAR_HEIGHT - 5 };
			int textW = MeasureText(memDC, g_state.trackText);

			HRGN clipRgn = CreateRectRgnIndirect(&scrollBox);
			SelectClipRgn(memDC, clipRgn);
			SetTextColor(memDC, COL_TEXT);

			if (textW <= boxW) {
				DrawTextW(memDC, g_state.trackText.c_str(), -1, &scrollBox, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
			} else {
				int totalSpan = textW + 40;
				int offset = (int)g_scrollOffset % totalSpan;
				RECT r1 = { scrollBox.left - offset, scrollBox.top, scrollBox.left - offset + textW, scrollBox.bottom };
				RECT r2 = { r1.right + 40, scrollBox.top, r1.right + 40 + textW, scrollBox.bottom };
				DrawTextW(memDC, g_state.trackText.c_str(), -1, &r1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
				DrawTextW(memDC, g_state.trackText.c_str(), -1, &r2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
			}
			SelectClipRgn(memDC, NULL);
			DeleteObject(clipRgn);
			rightX -= (boxW + 6);
			drawRightItem(L"\uF1BC", COL_GREEN); // Spotify Icon
		} else {
			g_hitboxes.mediaPrev = g_hitboxes.mediaPlay = g_hitboxes.mediaNext = {0};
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
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	WNDCLASSW wc = {};
	wc.lpfnWndProc = WndProc;
	wc.hInstance = hInstance;
	wc.lpszClassName = L"NanoBarClass";
	wc.hCursor = LoadCursor(NULL, IDC_HAND);
	RegisterClassW(&wc);
	int screenWidth = GetSystemMetrics(SM_CXSCREEN);
	g_hwnd = CreateWindowExW(
	             WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
	             L"NanoBarClass", L"NanoBar",
	             WS_POPUP | WS_VISIBLE,
	             0, 0, screenWidth, BAR_HEIGHT,
	             NULL, NULL, hInstance, NULL
	         );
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