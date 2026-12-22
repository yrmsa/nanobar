#include "state.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <deque>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "dwmapi.lib")

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#define DWMWCP_ROUND 2
#endif

namespace {

enum class ItemKind { App, Window, GlazeCmd, Calc, Clipboard, Generator, Shell };

struct LaunchItem {
	ItemKind kind;
	std::wstring title;
	std::wstring badge;
	std::wstring widePayload;
	std::string narrowPayload;
	wchar_t glyph;
	int score = 0;
};

constexpr int WIN_W = 640;
constexpr int INPUT_H = 50;
constexpr int ROW_H = 44;
constexpr int MAX_ROWS = 8;
constexpr int PAD = 10;

// Matching NanoBar Tokyo Night palette
constexpr COLORREF COL_BG        = RGB(13, 14, 22);
constexpr COLORREF COL_SURFACE   = RGB(34, 37, 55);
constexpr COLORREF COL_BORDER    = RGB(65, 72, 104);
constexpr COLORREF COL_ACCENT    = RGB(122, 162, 247);
constexpr COLORREF COL_TEXT      = RGB(169, 177, 214);
constexpr COLORREF COL_MUTED     = RGB(86, 95, 137);
constexpr COLORREF COL_DARK_TEXT = RGB(13, 14, 22);

HWND g_launcherHwnd = NULL;
std::wstring g_query;
int g_selectedIdx = 0;
std::vector<LaunchItem> g_staticItems;
std::vector<LaunchItem> g_results;
std::deque<std::wstring> g_clipHistory;

std::wstring ToLower(const std::wstring& s) {
	std::wstring out = s;
	for (wchar_t& c : out) c = (wchar_t)towlower(c);
	return out;
}

void CopyTextToClipboard(const std::wstring& text) {
	if (!OpenClipboard(g_launcherHwnd)) return;
	EmptyClipboard();
	size_t bytes = (text.size() + 1) * sizeof(wchar_t);
	HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
	if (hMem) {
		void* ptr = GlobalLock(hMem);
		if (ptr) {
			memcpy(ptr, text.c_str(), bytes);
			GlobalUnlock(hMem);
			SetClipboardData(CF_UNICODETEXT, hMem);
		} else {
			GlobalFree(hMem);
		}
	}
	CloseClipboard();
}

struct MathParser {
	const wchar_t* p;
	bool ok = true;

	void Skip() {
		while (*p == L' ' || *p == L'\t') ++p;
	}

	double ParseExpr() {
		double v = ParseTerm();
		while (ok) {
			Skip();
			if (*p == L'+') {
				++p;
				v += ParseTerm();
			} else if (*p == L'-') {
				++p;
				v -= ParseTerm();
			} else {
				break;
			}
		}
		return v;
	}

	double ParseTerm() {
		double v = ParseFactor();
		while (ok) {
			Skip();
			if (*p == L'*') {
				++p;
				v *= ParseFactor();
			} else if (*p == L'/') {
				++p;
				double d = ParseFactor();
				if (d == 0.0) {
					ok = false;
					return 0.0;
				}
				v /= d;
			} else {
				break;
			}
		}
		return v;
	}

	double ParseFactor() {
		Skip();
		if (*p == L'-') {
			++p;
			return -ParseFactor();
		}
		if (*p == L'+') {
			++p;
			return ParseFactor();
		}
		if (*p == L'(') {
			++p;
			double v = ParseExpr();
			Skip();
			if (*p == L')') ++p;
			else ok = false;
			return v;
		}
		wchar_t* end = nullptr;
		double v = wcstod(p, &end);
		if (end == p) {
			ok = false;
			return 0.0;
		}
		p = end;
		return v;
	}
};

bool EvalMath(const std::wstring& expr, std::wstring& outResult) {
	MathParser mp{ expr.c_str(), true };
	double val = mp.ParseExpr();
	mp.Skip();
	if (!mp.ok || *mp.p != L'\0' || !std::isfinite(val)) return false;
	wchar_t buf[64];
	if (std::floor(val) == val && std::fabs(val) < 1e14) {
		swprintf_s(buf, L"%.0f", val);
	} else {
		swprintf_s(buf, L"%.6g", val);
	}
	outResult = buf;
	return true;
}

std::wstring MakeUuid() {
	GUID guid;
	if (FAILED(CoCreateGuid(&guid))) return L"";
	wchar_t buf[64];
	swprintf_s(buf, L"%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
	           guid.Data1, guid.Data2, guid.Data3,
	           guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
	           guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
	return buf;
}

void ScanStartMenuDir(const std::wstring& dir) {
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW((dir + L"\\*").c_str(), &fd);
	if (hFind == INVALID_HANDLE_VALUE) return;

	do {
		if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
		std::wstring full = dir + L"\\" + fd.cFileName;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			ScanStartMenuDir(full);
		} else {
			std::wstring name = fd.cFileName;
			size_t dot = name.find_last_of(L'.');
			if (dot != std::wstring::npos) {
				std::wstring ext = ToLower(name.substr(dot));
				if (ext == L".lnk" || ext == L".exe") {
					std::wstring title = name.substr(0, dot);
					std::wstring low = ToLower(title);
					if (low.find(L"uninstall") != std::wstring::npos) continue;
					g_staticItems.push_back({ ItemKind::App, title, L"App", full, "", L'\uF413', 0 });
				}
			}
		}
	} while (FindNextFileW(hFind, &fd));
	FindClose(hFind);
}

void BuildStaticIndex() {
	g_staticItems.clear();

	g_staticItems.push_back({ ItemKind::GlazeCmd, L"GlazeWM: Toggle Floating", L"WM", L"", "command toggle-floating", L'\uF2D2', 0 });
	g_staticItems.push_back({ ItemKind::GlazeCmd, L"GlazeWM: Toggle Tiling Direction", L"WM", L"", "command toggle-tiling-direction", L'\uF07E', 0 });
	g_staticItems.push_back({ ItemKind::GlazeCmd, L"GlazeWM: Reload Config", L"WM", L"", "command wm-reload-config", L'\uF021', 0 });
	g_staticItems.push_back({ ItemKind::GlazeCmd, L"GlazeWM: Toggle Pause", L"WM", L"", "command wm-toggle-pause", L'\uF04C', 0 });
	for (int i = 1; i <= 9; ++i) {
		wchar_t t[64];
		swprintf_s(t, L"GlazeWM: Move Window to Workspace %d", i);
		g_staticItems.push_back({ ItemKind::GlazeCmd, t, L"WM", L"", "command move --workspace " + std::to_string(i), L'\uF061', 0 });
	}

	wchar_t path[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, 0, path))) ScanStartMenuDir(path);
	if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, path))) ScanStartMenuDir(path);

	std::sort(g_staticItems.begin(), g_staticItems.end(), [](const LaunchItem& a, const LaunchItem& b) {
		return a.title < b.title;
	});
	g_staticItems.erase(std::unique(g_staticItems.begin(), g_staticItems.end(), [](const LaunchItem& a, const LaunchItem& b) {
		return a.kind == b.kind && a.title == b.title;
	}), g_staticItems.end());
}

int FuzzyScore(const std::wstring& needleLow, const std::wstring& hay) {
	if (needleLow.empty()) return 1;
	std::wstring hayLow = ToLower(hay);
	if (hayLow.rfind(needleLow, 0) == 0) return 1000 - (int)hayLow.size();
	size_t pos = hayLow.find(needleLow);
	if (pos != std::wstring::npos) return 600 - (int)pos;

	size_t ni = 0;
	int score = 100;
	for (size_t hi = 0; hi < hayLow.size() && ni < needleLow.size(); ++hi) {
		if (hayLow[hi] == needleLow[ni]) {
			++ni;
			score += 10;
		}
	}
	return (ni == needleLow.size()) ? score : 0;
}

void RebuildResults() {
	g_results.clear();

	if (!g_query.empty() && g_query[0] == L'=') {
		std::wstring calcOut;
		if (EvalMath(g_query.substr(1), calcOut)) {
			g_results.push_back({ ItemKind::Calc, calcOut, L"Copy Result", calcOut, "", L'\uF1EC', 9999 });
		}
	} else if (!g_query.empty() && g_query[0] == L'>') {
		std::wstring cmd = g_query.substr(1);
		if (!cmd.empty()) {
			g_results.push_back({ ItemKind::Shell, cmd, L"Run Command", cmd, "", L'\uF120', 9999 });
		}
	}

	std::wstring qLow = ToLower(g_query);

	if (qLow == L"uuid" || qLow == L"guid") {
		std::wstring id = MakeUuid();
		if (!id.empty()) {
			g_results.push_back({ ItemKind::Generator, id, L"Copy UUID", id, "", L'\uF0C5', 9999 });
		}
	}

	if (qLow.rfind(L"clip", 0) == 0) {
		std::wstring filter = qLow.size() > 4 ? qLow.substr(5) : L"";
		for (const auto& entry : g_clipHistory) {
			if (filter.empty() || ToLower(entry).find(filter) != std::wstring::npos) {
				std::wstring preview = entry;
				for (wchar_t& c : preview) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
				if (preview.size() > 54) preview = preview.substr(0, 51) + L"...";
				g_results.push_back({ ItemKind::Clipboard, preview, L"Clipboard", entry, "", L'\uF0EA', 500 });
			}
		}
		g_selectedIdx = 0;
		return;
	}

	{
		std::lock_guard<std::mutex> lock(g_stateMutex);
		for (const auto& w : g_state.windows) {
			int s = FuzzyScore(qLow, w.title);
			if (s > 0) {
				g_results.push_back({ ItemKind::Window, w.title, L"Window", L"", "command focus --container-id " + w.id, L'\uF2D0', s + 50 });
			}
		}
	}

	for (const auto& item : g_staticItems) {
		int s = FuzzyScore(qLow, item.title);
		if (s > 0) {
			LaunchItem copy = item;
			copy.score = s;
			g_results.push_back(std::move(copy));
		}
	}

	std::sort(g_results.begin(), g_results.end(), [](const LaunchItem& a, const LaunchItem& b) {
		if (a.score != b.score) return a.score > b.score;
		return a.title < b.title;
	});

	if (g_results.size() > 32) g_results.resize(32);
	if (g_selectedIdx >= (int)g_results.size()) g_selectedIdx = 0;
}

void HideLauncher() {
	if (!g_launcherHwnd || !IsWindowVisible(g_launcherHwnd)) return;
	ShowWindow(g_launcherHwnd, SW_HIDE);
	g_query.clear();
	g_results.clear();
	SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

void ExecuteSelected() {
	if (g_selectedIdx < 0 || g_selectedIdx >= (int)g_results.size()) return;
	LaunchItem item = g_results[g_selectedIdx];
	HideLauncher();

	switch (item.kind) {
	case ItemKind::App:
		ShellExecuteW(NULL, L"open", item.widePayload.c_str(), NULL, NULL, SW_SHOWNORMAL);
		break;
	case ItemKind::Window:
	case ItemKind::GlazeCmd:
		SendGlazeWmCommand(item.narrowPayload);
		break;
	case ItemKind::Calc:
	case ItemKind::Clipboard:
	case ItemKind::Generator:
		CopyTextToClipboard(item.widePayload);
		break;
	case ItemKind::Shell: {
		std::wstring args = L"/c " + item.widePayload;
		ShellExecuteW(NULL, L"open", L"cmd.exe", args.c_str(), NULL, SW_SHOWNORMAL);
		break;
	}
	}
}

void ResizeAndPositionWindow() {
	int rows = (std::min)((int)g_results.size(), MAX_ROWS);
	int totalH = INPUT_H + (rows > 0 ? rows * ROW_H + PAD : 0);

	POINT pt;
	GetCursorPos(&pt);
	HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = { sizeof(mi) };
	GetMonitorInfoW(mon, &mi);
	int monW = mi.rcWork.right - mi.rcWork.left;
	int monH = mi.rcWork.bottom - mi.rcWork.top;
	int x = mi.rcWork.left + (monW - WIN_W) / 2;
	int y = mi.rcWork.top + (monH / 5);
	SetWindowPos(g_launcherHwnd, HWND_TOPMOST, x, y, WIN_W, totalH, SWP_NOACTIVATE);
}
void DrawPill(HDC hdc, RECT r, COLORREF bg, int radius = 6) {
	HBRUSH b = CreateSolidBrush(bg);
	HBRUSH oldB = (HBRUSH)SelectObject(hdc, b);
	HPEN oldP = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
	RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
	SelectObject(hdc, oldB);
	SelectObject(hdc, oldP);
	DeleteObject(b);
}
LRESULT CALLBACK LauncherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	switch (msg) {
	case WM_ACTIVATE:
		if (LOWORD(wParam) == WA_INACTIVE) HideLauncher();
		return 0;
	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE) {
			HideLauncher();
			return 0;
		} else if (wParam == VK_DOWN) {
			if (!g_results.empty()) {
				g_selectedIdx = (g_selectedIdx + 1) % (int)g_results.size();
				InvalidateRect(hwnd, NULL, FALSE);
			}
			return 0;
		} else if (wParam == VK_UP) {
			if (!g_results.empty()) {
				g_selectedIdx = (g_selectedIdx - 1 + (int)g_results.size()) % (int)g_results.size();
				InvalidateRect(hwnd, NULL, FALSE);
			}
			return 0;
		} else if (wParam == VK_RETURN) {
			ExecuteSelected();
			return 0;
		}
		break;
	case WM_CHAR:
		if (wParam == VK_BACK) {
			if (!g_query.empty()) {
				g_query.pop_back();
				g_selectedIdx = 0;
				RebuildResults();
				ResizeAndPositionWindow();
				InvalidateRect(hwnd, NULL, FALSE);
			}
			return 0;
		} else if (wParam >= 32 && wParam != 127) {
			g_query.push_back((wchar_t)wParam);
			g_selectedIdx = 0;
			RebuildResults();
			ResizeAndPositionWindow();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		break;
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC hdc = BeginPaint(hwnd, &ps);
		RECT rc;
		GetClientRect(hwnd, &rc);
		HDC memDC = CreateCompatibleDC(hdc);
		HBITMAP memBmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
		HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);
		HBRUSH bgBrush = CreateSolidBrush(COL_BG);
		FillRect(memDC, &rc, bgBrush);
		DeleteObject(bgBrush);
		HBRUSH borderBrush = CreateSolidBrush(COL_BORDER);
		FrameRect(memDC, &rc, borderBrush);
		DeleteObject(borderBrush);
		HFONT font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
		                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                         CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"JetBrainsMono NF");
		HFONT smallFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
		                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                              CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"JetBrainsMono NF");
		HFONT oldFont = (HFONT)SelectObject(memDC, font);
		SetBkMode(memDC, TRANSPARENT);
		RECT iconR = { 16, 0, 44, INPUT_H };
		SetTextColor(memDC, COL_ACCENT);
		DrawTextW(memDC, L"\uF002", -1, &iconR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		RECT inputR = { 48, 0, rc.right - 16, INPUT_H };
		if (g_query.empty()) {
			SetTextColor(memDC, COL_MUTED);
			DrawTextW(memDC, L"Apps, windows, =math, clip, uuid, >cmd...", -1, &inputR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		} else {
			SetTextColor(memDC, COL_TEXT);
			DrawTextW(memDC, g_query.c_str(), -1, &inputR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		}
		if (!g_results.empty()) {
			HPEN pen = CreatePen(PS_SOLID, 1, COL_SURFACE);
			HPEN oldPen = (HPEN)SelectObject(memDC, pen);
			MoveToEx(memDC, 12, INPUT_H, NULL);
			LineTo(memDC, rc.right - 12, INPUT_H);
			SelectObject(memDC, oldPen);
			DeleteObject(pen);
		}
		int count = (std::min)((int)g_results.size(), MAX_ROWS);
		for (int i = 0; i < count; ++i) {
			const auto& item = g_results[i];
			int top = INPUT_H + 4 + i * ROW_H;
			RECT rowR = { 10, top, rc.right - 10, top + ROW_H - 4 };
			bool sel = (i == g_selectedIdx);
			if (sel) DrawPill(memDC, rowR, COL_ACCENT, 6);
			wchar_t glyphStr[2] = { item.glyph, 0 };
			RECT gR = { rowR.left + 12, rowR.top, rowR.left + 38, rowR.bottom };
			SetTextColor(memDC, sel ? COL_DARK_TEXT : COL_ACCENT);
			DrawTextW(memDC, glyphStr, 1, &gR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
			RECT tR = { rowR.left + 42, rowR.top, rowR.right - 110, rowR.bottom };
			SetTextColor(memDC, sel ? COL_DARK_TEXT : COL_TEXT);
			DrawTextW(memDC, item.title.c_str(), -1, &tR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
			SelectObject(memDC, smallFont);
			RECT bR = { rowR.right - 105, rowR.top, rowR.right - 12, rowR.bottom };
			SetTextColor(memDC, sel ? COL_DARK_TEXT : COL_MUTED);
			DrawTextW(memDC, item.badge.c_str(), -1, &bR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
			SelectObject(memDC, font);
		}
		BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDC, 0, 0, SRCCOPY);
		SelectObject(memDC, oldFont);
		DeleteObject(font);
		DeleteObject(smallFont);
		SelectObject(memDC, oldBmp);
		DeleteObject(memBmp);
		DeleteDC(memDC);
		EndPaint(hwnd, &ps);
		return 0;
	}
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}
} // namespace
void InitLauncher(HINSTANCE hInst, HWND) {
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	BuildStaticIndex();
	WNDCLASSW wc = {};
	wc.lpfnWndProc = LauncherWndProc;
	wc.hInstance = hInst;
	wc.lpszClassName = L"NanoLauncherClass";
	wc.hCursor = LoadCursor(NULL, IDC_ARROW);
	RegisterClassW(&wc);
	g_launcherHwnd = CreateWindowExW(
	                     WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
	                     L"NanoLauncherClass", L"NanoLauncher",
	                     WS_POPUP,
	                     0, 0, WIN_W, INPUT_H,
	                     NULL, NULL, hInst, NULL
	                 );
	if (g_launcherHwnd) {
		DWORD pref = DWMWCP_ROUND;
		DwmSetWindowAttribute(g_launcherHwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
	}
}
void ToggleLauncher() {
	if (!g_launcherHwnd) return;
	if (IsWindowVisible(g_launcherHwnd)) {
		HideLauncher();
		return;
	}
	g_query.clear();
	g_selectedIdx = 0;
	SendGlazeWmCommand("query windows");
	RebuildResults();
	ResizeAndPositionWindow();
	ShowWindow(g_launcherHwnd, SW_SHOW);
	keybd_event(0, 0, 0, 0);
	SetForegroundWindow(g_launcherHwnd);
	SetFocus(g_launcherHwnd);
	InvalidateRect(g_launcherHwnd, NULL, FALSE);
}
void OnLauncherWindowsUpdated() {
	if (g_launcherHwnd && IsWindowVisible(g_launcherHwnd)) {
		RebuildResults();
		ResizeAndPositionWindow();
		InvalidateRect(g_launcherHwnd, NULL, FALSE);
	}
}
void OnLauncherClipboardUpdate() {
	if (!OpenClipboard(NULL)) return;
	HANDLE hData = GetClipboardData(CF_UNICODETEXT);
	if (hData) {
		const wchar_t* psz = static_cast<const wchar_t*>(GlobalLock(hData));
		if (psz) {
			size_t len = wcsnlen(psz, 16385);
			if (len > 0 && len <= 16384) {
				std::wstring entry(psz, len);
				if (g_clipHistory.empty() || g_clipHistory.front() != entry) {
					g_clipHistory.erase(std::remove(g_clipHistory.begin(), g_clipHistory.end(), entry), g_clipHistory.end());
					g_clipHistory.push_front(std::move(entry));
					if (g_clipHistory.size() > 20) g_clipHistory.pop_back();
				}
			}
			GlobalUnlock(hData);
		}
	}
	CloseClipboard();
}