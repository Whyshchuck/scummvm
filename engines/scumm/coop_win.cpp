/* ScummVM - Graphic Adventure Engine
 *
 * ScummVM is the legal property of its developers, whose names
 * are too numerous to list here. Please refer to the COPYRIGHT
 * file distributed with this source distribution.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

// Split screen on one computer: one window holds both copies of the game,
// side by side, each listening to one mouse. The window belongs to the host;
// each copy puts its own game window into it as a child. The devices are read
// directly (raw input), which is the only way to tell two mice apart; the
// system's own pointer is parked out of the way meanwhile.

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include "scumm/coop_win.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <stdlib.h>

namespace Scumm {

static CRITICAL_SECTION g_coopLock;
static CoopRaw g_coopQueue[512];
static int g_coopQueued = 0;
static HWND g_coopWindow = nullptr;
static bool g_coopParked = false;
static HWND g_coopScreen = nullptr;
static bool g_coopInside = false;
static const wchar_t *kCoopScreenClass = L"ScummVMCoopScreen";
// SCUMMVM_COOP_SPLIT=test: the window is kept out of sight and nobody's
// mouse or keyboard is touched (for trying things out).
static bool g_coopTest = false;
static long g_coopPaints = 0;

static void coopPush(const CoopRaw &ev) {
	EnterCriticalSection(&g_coopLock);
	if (g_coopQueued < 512)
		g_coopQueue[g_coopQueued++] = ev;
	LeaveCriticalSection(&g_coopLock);
}

static LRESULT CALLBACK coopProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_INPUT) {
		RAWINPUT raw;
		UINT size = sizeof(raw);
		if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1) {
			CoopRaw ev;
			memset(&ev, 0, sizeof(ev));
			ev.device = (unsigned long long)(UINT_PTR)raw.header.hDevice;
			if (raw.header.dwType == RIM_TYPEMOUSE) {
				const RAWMOUSE &m = raw.data.mouse;
				// (A tablet or a remote session reports places, not movement.)
				if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE) && (m.lLastX || m.lLastY)) {
					ev.dx = m.lLastX;
					ev.dy = m.lLastY;
					coopPush(ev);
					ev.dx = ev.dy = 0;
				}
				static const struct { USHORT flag; int button; } buttons[4] = {
					{ RI_MOUSE_LEFT_BUTTON_DOWN, 1 }, { RI_MOUSE_LEFT_BUTTON_UP, 2 },
					{ RI_MOUSE_RIGHT_BUTTON_DOWN, 3 }, { RI_MOUSE_RIGHT_BUTTON_UP, 4 }
				};
				for (int i = 0; i < 4; i++) {
					if (m.usButtonFlags & buttons[i].flag) {
						ev.button = buttons[i].button;
						coopPush(ev);
					}
				}
			} else if (raw.header.dwType == RIM_TYPEKEYBOARD) {
				ev.key = raw.data.keyboard.VKey;
				ev.keyDown = !(raw.data.keyboard.Flags & RI_KEY_BREAK);
				if (ev.key && ev.key != 0xFF)
					coopPush(ev);
			}
		}
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

// What the window says around the pictures: who plays in each half, a note
// for each (a player who has no mouse yet is asked to click), the keys.
static bool g_coopSplit = false;
static wchar_t g_coopLabel[2][48];
static wchar_t g_coopNote[2][64];

// Where a game's picture goes in the window: all of it for one game, a half
// each for two; always 4:3, with room for a line of text below.
static RECT coopPicture(const RECT &client, bool split, int side) {
	int w = client.right, h = client.bottom;
	int line = h / 36;
	int pw, ph, x;
	if (split) {
		int half = w / 2, margin = w / 96;
		pw = half - 2 * margin;
		ph = pw * 3 / 4;
		if (ph > h - 5 * line) {
			ph = h - 5 * line;
			pw = ph * 4 / 3;
		}
		// A whole number of screen pixels for every pixel of the game, when
		// that costs little of the size.
		int k = half / 320;
		if (k >= 1 && k * 240 <= h - 5 * line && k * 320 * 100 >= pw * 88) {
			pw = k * 320;
			ph = k * 240;
		}
		x = side * half + (half - pw) / 2;
	} else {
		ph = h - 3 * line;
		pw = ph * 4 / 3;
		if (pw > w) {
			pw = w;
			ph = pw * 3 / 4;
		}
		int k = pw / 320;
		if (k >= 1 && k * 320 * 100 >= pw * 88) {
			pw = k * 320;
			ph = k * 240;
		}
		x = (w - pw) / 2;
	}
	RECT r;
	r.left = x;
	r.top = (h - ph) / 2 - (split ? line / 2 : 0);
	if (r.top < 0)
		r.top = 0;
	r.right = x + pw;
	r.bottom = r.top + ph;
	return r;
}

static void coopPaint(HWND hwnd) {
	PAINTSTRUCT ps;
	HDC screen = BeginPaint(hwnd, &ps);
	RECT client;
	GetClientRect(hwnd, &client);
	g_coopPaints++;
	// (Drawn aside and shown at once, so that nothing blinks.)
	HDC dc = CreateCompatibleDC(screen);
	HBITMAP picture = CreateCompatibleBitmap(screen, client.right, client.bottom);
	HGDIOBJ oldPicture = SelectObject(dc, picture);
	FillRect(dc, &client, (HBRUSH)GetStockObject(BLACK_BRUSH));
	int line = client.bottom / 36;
	HFONT font = CreateFontW(line, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
	HFONT small = CreateFontW(line * 3 / 4, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
	HGDIOBJ old = SelectObject(dc, font);
	SetBkMode(dc, TRANSPARENT);

	EnterCriticalSection(&g_coopLock);
	bool split = g_coopSplit;
	wchar_t label[2][48], note[2][64];
	memcpy(label, g_coopLabel, sizeof(label));
	memcpy(note, g_coopNote, sizeof(note));
	LeaveCriticalSection(&g_coopLock);

	for (int side = 0; side < (split ? 2 : 1); side++) {
		RECT pic = coopPicture(client, split, side);
		// A thin frame around the picture.
		RECT frame = { pic.left - 2, pic.top - 2, pic.right + 2, pic.bottom + 2 };
		HBRUSH edge = CreateSolidBrush(RGB(70, 60, 90));
		FrameRect(dc, &frame, edge);
		DeleteObject(edge);
		if (!split)
			break;
		RECT text = { pic.left, pic.bottom + line / 3, pic.right, pic.bottom + line / 3 + line * 3 / 2 };
		bool asking = note[side][0] != 0;
		SetTextColor(dc, asking ? RGB(255, 230, 90) : RGB(200, 195, 215));
		wchar_t both[128];
		wsprintfW(both, asking ? L"%s  \x2014  %s" : L"%s", label[side], note[side]);
		DrawTextW(dc, both, -1, &text, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
	}

	SelectObject(dc, small);
	SetTextColor(dc, RGB(110, 105, 125));
	RECT keys = { 0, client.bottom - line * 3 / 2, client.right, client.bottom };
	DrawTextW(dc, L"F5  menu        F10  quit", -1, &keys, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);

	SelectObject(dc, old);
	DeleteObject(font);
	DeleteObject(small);
	BitBlt(screen, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
	SelectObject(dc, oldPicture);
	DeleteObject(picture);
	DeleteDC(dc);
	EndPaint(hwnd, &ps);
}

// The window both games are shown in.
static LRESULT CALLBACK coopScreenProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_PAINT) {
		coopPaint(hwnd);
		return 0;
	}
	if (msg == WM_ERASEBKGND)
		return 1;
	if (msg == WM_CLOSE) {
		// Closing it is leaving the game: the same as F10.
		CoopRaw ev;
		memset(&ev, 0, sizeof(ev));
		ev.key = VK_F10;
		ev.keyDown = true;
		coopPush(ev);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool g_coopIsHost = false;

static DWORD WINAPI coopThread(LPVOID started) {
	WNDCLASSW wc;
	memset(&wc, 0, sizeof(wc));
	wc.lpfnWndProc = coopProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"ScummVMCoopInput";
	RegisterClassW(&wc);
	HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
	if (g_coopIsHost) {
		WNDCLASSW sc;
		memset(&sc, 0, sizeof(sc));
		sc.lpfnWndProc = coopScreenProc;
		sc.hInstance = wc.hInstance;
		sc.lpszClassName = kCoopScreenClass;
		sc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
		wchar_t icon[MAX_PATH];
		if (GetEnvironmentVariableW(L"SCUMMVM_COOP_ICON", icon, MAX_PATH))
			sc.hIcon = (HICON)LoadImageW(nullptr, icon, IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
		RegisterClassW(&sc);
		MONITORINFO mi;
		mi.cbSize = sizeof(mi);
		GetMonitorInfoW(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
		if (g_coopTest) {
			g_coopScreen = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kCoopScreenClass, L"Day of the Tentacle", WS_POPUP | WS_CLIPCHILDREN,
				-20000, 0, 1920, 1080, nullptr, nullptr, wc.hInstance, nullptr);
			ShowWindow(g_coopScreen, SW_SHOWNOACTIVATE);
		} else {
			g_coopScreen = CreateWindowExW(0, kCoopScreenClass, L"Day of the Tentacle", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
				mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
				nullptr, nullptr, wc.hInstance, nullptr);
		}
	}
	RAWINPUTDEVICE dev[2];
	dev[0].usUsagePage = 1;
	dev[0].usUsage = 2; // mice
	dev[0].dwFlags = RIDEV_INPUTSINK;
	dev[0].hwndTarget = hwnd;
	dev[1] = dev[0];
	dev[1].usUsage = 6; // keyboards
	if (!g_coopTest)
		RegisterRawInputDevices(dev, 2, sizeof(RAWINPUTDEVICE));
	SetEvent((HANDLE)started);
	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
		DispatchMessageW(&msg);
	return 0;
}

bool coopWinStart(bool host) {
	g_coopIsHost = host;
	const char *how = getenv("SCUMMVM_COOP_SPLIT");
	g_coopTest = how && !strcmp(how, "test");
	if (g_coopTest)
		kCoopScreenClass = L"ScummVMCoopScreenTest";
	InitializeCriticalSection(&g_coopLock);
	HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	HANDLE thread = CreateThread(nullptr, 0, coopThread, started, 0, nullptr);
	if (!thread)
		return false;
	WaitForSingleObject(started, 2000);
	CloseHandle(started);
	CloseHandle(thread);
	return true;
}

int coopWinPoll(CoopRaw *out, int max) {
	EnterCriticalSection(&g_coopLock);
	int n = g_coopQueued < max ? g_coopQueued : max;
	memcpy(out, g_coopQueue, n * sizeof(CoopRaw));
	memmove(g_coopQueue, g_coopQueue + n, (g_coopQueued - n) * sizeof(CoopRaw));
	g_coopQueued -= n;
	LeaveCriticalSection(&g_coopLock);
	return n;
}

static BOOL CALLBACK coopFindWindow(HWND hwnd, LPARAM) {
	DWORD pid = 0;
	GetWindowThreadProcessId(hwnd, &pid);
	if (pid != GetCurrentProcessId() || GetWindow(hwnd, GW_OWNER))
		return TRUE;
	wchar_t cls[64];
	GetClassNameW(hwnd, cls, 64);
	if (wcscmp(cls, L"SDL_app") != 0)
		return TRUE;
	g_coopWindow = hwnd;
	return FALSE;
}

// Put the game's window where it belongs: inside the one window both copies
// share. False while one of the two windows is not there yet.
bool coopWinLayout(int layout) {
	if (!g_coopWindow || !IsWindow(g_coopWindow)) {
		g_coopWindow = nullptr;
		g_coopInside = false;
		EnumWindows(coopFindWindow, 0);
		if (!g_coopWindow)
			return false;
	}
	if (!g_coopScreen || !IsWindow(g_coopScreen)) {
		g_coopInside = false;
		g_coopScreen = FindWindowW(kCoopScreenClass, nullptr);
		if (!g_coopScreen)
			return false;
	}
	if (!g_coopInside) {
		ShowWindow(g_coopWindow, SW_HIDE);
		SetWindowLongPtrW(g_coopWindow, GWL_STYLE, WS_CHILD | WS_CLIPSIBLINGS);
		SetWindowLongPtrW(g_coopWindow, GWL_EXSTYLE, 0);
		SetParent(g_coopWindow, g_coopScreen);
		g_coopInside = true;
	}
	if (layout == kCoopLayoutHidden) {
		ShowWindow(g_coopWindow, SW_HIDE);
		return true;
	}
	RECT client;
	GetClientRect(g_coopScreen, &client);
	RECT r = coopPicture(client, layout != kCoopLayoutWhole, layout == kCoopLayoutRight ? 1 : 0);
	SetWindowPos(g_coopWindow, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
	if (g_coopIsHost && layout == kCoopLayoutWhole && !g_coopTest)
		SetForegroundWindow(g_coopScreen);
	return true;
}

// The game's window is still where it was put.
bool coopWinStill() {
	return g_coopWindow && g_coopScreen && IsWindow(g_coopWindow) && GetParent(g_coopWindow) == g_coopScreen;
}

long coopWinPaints() {
	return g_coopPaints;
}

bool coopWinTest() {
	return g_coopTest;
}

// What the window says around the pictures (the host's business).
void coopWinDecor(int split, const char *left, const char *right, const char *noteLeft, const char *noteRight) {
	if (!g_coopScreen)
		return;
	wchar_t label[2][48], note[2][64];
	// (They are compared whole.)
	memset(label, 0, sizeof(label));
	memset(note, 0, sizeof(note));
	MultiByteToWideChar(CP_UTF8, 0, left, -1, label[0], 48);
	MultiByteToWideChar(CP_UTF8, 0, right, -1, label[1], 48);
	MultiByteToWideChar(CP_UTF8, 0, noteLeft, -1, note[0], 64);
	MultiByteToWideChar(CP_UTF8, 0, noteRight, -1, note[1], 64);
	EnterCriticalSection(&g_coopLock);
	bool same = g_coopSplit == (split != 0) && !memcmp(label, g_coopLabel, sizeof(label)) && !memcmp(note, g_coopNote, sizeof(note));
	if (!same) {
		g_coopSplit = split != 0;
		memcpy(g_coopLabel, label, sizeof(label));
		memcpy(g_coopNote, note, sizeof(note));
	}
	LeaveCriticalSection(&g_coopLock);
	if (!same)
		InvalidateRect(g_coopScreen, nullptr, FALSE);
}

// One of the copies of the game is what the user is looking at.
bool coopWinActive() {
	if (g_coopTest)
		return true;
	HWND fg = GetForegroundWindow();
	if (!fg)
		return false;
	if (fg == g_coopWindow || fg == g_coopScreen)
		return true;
	DWORD pid = 0;
	GetWindowThreadProcessId(fg, &pid);
	if (pid == GetCurrentProcessId())
		return true;
	wchar_t mine[MAX_PATH], theirs[MAX_PATH];
	DWORD len = MAX_PATH;
	GetModuleFileNameW(nullptr, mine, MAX_PATH);
	HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!process)
		return false;
	bool same = QueryFullProcessImageNameW(process, 0, theirs, &len) && _wcsicmp(mine, theirs) == 0;
	CloseHandle(process);
	return same;
}

// Keep the system's pointer in one spot, where the two halves meet, so that
// it neither shows nor clicks on anything else.
void coopWinPark(bool on) {
	if (g_coopTest)
		return;
	if (on) {
		MONITORINFO mi;
		mi.cbSize = sizeof(mi);
		GetMonitorInfoW(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
		RECT spot;
		spot.left = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;
		spot.top = mi.rcMonitor.bottom - 2;
		spot.right = spot.left + 1;
		spot.bottom = spot.top + 1;
		ClipCursor(&spot);
		g_coopParked = true;
	} else if (g_coopParked) {
		ClipCursor(nullptr);
		g_coopParked = false;
	}
}

// How many pixels across the game's picture is in its window.
int coopWinGameWidth() {
	RECT r;
	if (!g_coopWindow || !GetClientRect(g_coopWindow, &r) || r.right <= 0)
		return 640;
	int w = r.right, fit = r.bottom * 4 / 3;
	return w < fit ? w : fit;
}

} // End of namespace Scumm

#else

namespace Scumm {

bool coopWinStart(bool) { return false; }
int coopWinPoll(CoopRaw *, int) { return 0; }
bool coopWinLayout(int) { return true; }
void coopWinDecor(int, const char *, const char *, const char *, const char *) {}
bool coopWinActive() { return false; }
bool coopWinStill() { return true; }
long coopWinPaints() { return 0; }
bool coopWinTest() { return false; }
void coopWinPark(bool) {}
int coopWinGameWidth() { return 640; }

} // End of namespace Scumm

#endif
