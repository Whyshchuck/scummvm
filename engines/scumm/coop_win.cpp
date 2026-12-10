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

namespace Scumm {

static CRITICAL_SECTION g_coopLock;
static CoopRaw g_coopQueue[512];
static int g_coopQueued = 0;
static HWND g_coopWindow = nullptr;
static bool g_coopParked = false;
static HWND g_coopScreen = nullptr;
static bool g_coopInside = false;
static const wchar_t *const kCoopScreenClass = L"ScummVMCoopScreen";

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

// The window both games are shown in.
static LRESULT CALLBACK coopScreenProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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
		sc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1001));
		RegisterClassW(&sc);
		MONITORINFO mi;
		mi.cbSize = sizeof(mi);
		GetMonitorInfoW(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
		g_coopScreen = CreateWindowExW(0, kCoopScreenClass, L"Day of the Tentacle", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
			mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
			nullptr, nullptr, wc.hInstance, nullptr);
	}
	RAWINPUTDEVICE dev[2];
	dev[0].usUsagePage = 1;
	dev[0].usUsage = 2; // mice
	dev[0].dwFlags = RIDEV_INPUTSINK;
	dev[0].hwndTarget = hwnd;
	dev[1] = dev[0];
	dev[1].usUsage = 6; // keyboards
	RegisterRawInputDevices(dev, 2, sizeof(RAWINPUTDEVICE));
	SetEvent((HANDLE)started);
	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
		DispatchMessageW(&msg);
	return 0;
}

bool coopWinStart(bool host) {
	g_coopIsHost = host;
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
	RECT r;
	GetClientRect(g_coopScreen, &r);
	int x = 0, w = r.right, h = r.bottom;
	if (layout == kCoopLayoutLeft) {
		w /= 2;
	} else if (layout == kCoopLayoutRight) {
		x = w / 2;
		w -= w / 2;
	}
	SetWindowPos(g_coopWindow, HWND_TOP, x, 0, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
	if (g_coopIsHost && layout == kCoopLayoutWhole)
		SetForegroundWindow(g_coopScreen);
	return true;
}

// One of the copies of the game is what the user is looking at.
bool coopWinActive() {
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
bool coopWinActive() { return false; }
void coopWinPark(bool) {}
int coopWinGameWidth() { return 640; }

} // End of namespace Scumm

#endif
