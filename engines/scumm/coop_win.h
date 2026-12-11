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

#ifndef SCUMM_COOP_WIN_H
#define SCUMM_COOP_WIN_H

namespace Scumm {

// What a mouse or the keyboard did, straight from the device.
struct CoopRaw {
	unsigned long long device;
	int dx, dy;
	int button; // 1/2: left down/up, 3/4: right down/up
	int key;    // virtual key code
	bool keyDown;
};

enum CoopLayout {
	kCoopLayoutNone = -1,
	kCoopLayoutHidden = 0,
	kCoopLayoutWhole = 1,
	kCoopLayoutLeft = 2,
	kCoopLayoutRight = 3
};

bool coopWinStart(bool host);
int coopWinPoll(CoopRaw *out, int max);
bool coopWinLayout(int layout);
void coopWinDecor(int split, const char *left, const char *right, const char *noteLeft, const char *noteRight);
bool coopWinActive();
bool coopWinStill();
long coopWinPaints();
bool coopWinTest();
void coopWinPark(bool on);
int coopWinGameWidth();

} // End of namespace Scumm

#endif
