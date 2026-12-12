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

// Two mice at one computer: the devices are read directly (raw input), which
// is the only way to tell them apart. The system's own pointer is kept in one
// spot of the game's window meanwhile, so that it neither shows nor wanders
// off to click on something else.

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include "gob/twomice.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

namespace Gob {

static CRITICAL_SECTION g_miceLock;
static TwoMiceRaw g_miceQueue[1024];
static int g_miceQueued = 0;
static HWND g_miceWindow = nullptr;
static bool g_miceParked = false;

static void micePush(const TwoMiceRaw &ev) {
	EnterCriticalSection(&g_miceLock);
	if (g_miceQueued < 1024)
		g_miceQueue[g_miceQueued++] = ev;
	LeaveCriticalSection(&g_miceLock);
}

static LRESULT CALLBACK miceProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_INPUT) {
		RAWINPUT raw;
		UINT size = sizeof(raw);
		if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
				raw.header.dwType == RIM_TYPEMOUSE) {
			TwoMiceRaw ev;
			memset(&ev, 0, sizeof(ev));
			ev.device = (unsigned long long)(UINT_PTR)raw.header.hDevice;
			const RAWMOUSE &m = raw.data.mouse;
			// (A tablet or a remote session reports places, not movement.)
			if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE) && (m.lLastX || m.lLastY)) {
				ev.dx = m.lLastX;
				ev.dy = m.lLastY;
				micePush(ev);
				ev.dx = ev.dy = 0;
			}
			static const struct { USHORT flag; int button; } buttons[4] = {
				{ RI_MOUSE_LEFT_BUTTON_DOWN, 1 }, { RI_MOUSE_LEFT_BUTTON_UP, 2 },
				{ RI_MOUSE_RIGHT_BUTTON_DOWN, 3 }, { RI_MOUSE_RIGHT_BUTTON_UP, 4 }
			};
			for (int i = 0; i < 4; i++) {
				if (m.usButtonFlags & buttons[i].flag) {
					ev.button = buttons[i].button;
					micePush(ev);
				}
			}
		}
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI miceThread(LPVOID started) {
	WNDCLASSW wc;
	memset(&wc, 0, sizeof(wc));
	wc.lpfnWndProc = miceProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"ScummVMTwoMiceInput";
	RegisterClassW(&wc);
	HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
	RAWINPUTDEVICE dev;
	dev.usUsagePage = 1;
	dev.usUsage = 2; // mice
	dev.dwFlags = RIDEV_INPUTSINK;
	dev.hwndTarget = hwnd;
	RegisterRawInputDevices(&dev, 1, sizeof(RAWINPUTDEVICE));
	SetEvent((HANDLE)started);
	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
		DispatchMessageW(&msg);
	return 0;
}

bool twoMiceWinStart(bool test) {
	InitializeCriticalSection(&g_miceLock);
	// (In a test nobody's mouse is touched.)
	if (test)
		return true;
	HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	HANDLE thread = CreateThread(nullptr, 0, miceThread, started, 0, nullptr);
	if (!thread)
		return false;
	WaitForSingleObject(started, 2000);
	CloseHandle(started);
	CloseHandle(thread);
	return true;
}

int twoMiceWinPoll(TwoMiceRaw *out, int max) {
	EnterCriticalSection(&g_miceLock);
	int n = g_miceQueued < max ? g_miceQueued : max;
	memcpy(out, g_miceQueue, n * sizeof(TwoMiceRaw));
	memmove(g_miceQueue, g_miceQueue + n, (g_miceQueued - n) * sizeof(TwoMiceRaw));
	g_miceQueued -= n;
	LeaveCriticalSection(&g_miceLock);
	return n;
}

static BOOL CALLBACK miceFindWindow(HWND hwnd, LPARAM) {
	DWORD pid = 0;
	GetWindowThreadProcessId(hwnd, &pid);
	if (pid != GetCurrentProcessId() || GetWindow(hwnd, GW_OWNER))
		return TRUE;
	wchar_t cls[64];
	GetClassNameW(hwnd, cls, 64);
	if (wcscmp(cls, L"SDL_app") != 0)
		return TRUE;
	g_miceWindow = hwnd;
	return FALSE;
}

static HWND miceWindow() {
	if (!g_miceWindow || !IsWindow(g_miceWindow)) {
		g_miceWindow = nullptr;
		EnumWindows(miceFindWindow, 0);
	}
	return g_miceWindow;
}

// The game's window is what the players are looking at.
bool twoMiceWinActive() {
	HWND window = miceWindow();
	return window && GetForegroundWindow() == window;
}

static bool g_miceWhole = false;

// Over the whole screen the window is kept above the taskbar, which would
// cover the bottom line of the game otherwise, but only while it is the one
// in use, so that another program can still be brought in front of it.
static void miceOnTop(HWND window, bool on) {
	if (!window)
		return;
	// (What the window really is, not what it was last made: the library
	// that owns it takes it down from the top whenever it places it anew.)
	bool is = (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
	if (on == is)
		return;
	SetWindowPos(window, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void twoMiceWinPark(bool on) {
	HWND window = miceWindow();
	miceOnTop(window, on && g_miceWhole);
	if (on && window) {
		RECT client;
		GetClientRect(window, &client);
		POINT middle = { client.right / 2, client.bottom / 2 };
		ClientToScreen(window, &middle);
		RECT spot = { middle.x, middle.y, middle.x + 1, middle.y + 1 };
		ClipCursor(&spot);
		g_miceParked = true;
	} else if (g_miceParked) {
		ClipCursor(nullptr);
		g_miceParked = false;
	}
}

// The window without its frame, over the whole of the screen it is on (one
// line short of it, so that the system does not take it for a full-screen
// program and change the way the screen is driven), and back.
static WINDOWPLACEMENT g_micePlacement;
static LONG_PTR g_miceStyle = 0;

void twoMiceWinWholeScreen(bool on) {
	HWND window = miceWindow();
	if (!window)
		return;
	if (on) {
		g_micePlacement.length = sizeof(g_micePlacement);
		GetWindowPlacement(window, &g_micePlacement);
		g_miceStyle = GetWindowLongPtrW(window, GWL_STYLE);
		MONITORINFO mi;
		mi.cbSize = sizeof(mi);
		GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi);
		ShowWindow(window, SW_RESTORE);
		SetWindowLongPtrW(window, GWL_STYLE, (g_miceStyle & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU)) | WS_POPUP);
		SetWindowPos(window, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
			mi.rcMonitor.bottom - mi.rcMonitor.top - 1, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
		g_miceWhole = true;
		miceOnTop(window, GetForegroundWindow() == window);
	} else if (g_miceStyle) {
		g_miceWhole = false;
		miceOnTop(window, false);
		SetWindowLongPtrW(window, GWL_STYLE, g_miceStyle);
		SetWindowPlacement(window, &g_micePlacement);
		SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
	}
}

// How many pixels across the game's picture is in its window.
int twoMiceWinGameWidth() {
	RECT r;
	HWND window = miceWindow();
	if (!window || !GetClientRect(window, &r) || r.right <= 0)
		return 960;
	int w = r.right, fit = r.bottom * 4 / 3;
	return w < fit ? w : fit;
}

} // End of namespace Gob

#else

namespace Gob {

bool twoMiceWinStart(bool test) { return test; }
int twoMiceWinPoll(TwoMiceRaw *, int) { return 0; }
bool twoMiceWinActive() { return false; }
void twoMiceWinPark(bool) {}
int twoMiceWinGameWidth() { return 960; }
void twoMiceWinWholeScreen(bool) {}

} // End of namespace Gob

#endif
