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

#ifndef GOB_TWOMICE_H
#define GOB_TWOMICE_H

#include "common/scummsys.h"
#include "common/array.h"
#include "common/str.h"

#include "gob/util.h"

namespace Gob {

class GobEngine;

// What a mouse did, as the system reports it for each device.
struct TwoMiceRaw {
	unsigned long long device;
	int dx, dy;
	int button; // 1 left down, 2 left up, 3 right down, 4 right up
	bool absolute; // dx, dy is a place in the game's picture (tests)
	int time;      // when, in a test
};

bool twoMiceWinStart(bool test);
int twoMiceWinPoll(TwoMiceRaw *out, int max);
bool twoMiceWinActive();
void twoMiceWinPark(bool on);
int twoMiceWinGameWidth();
void twoMiceWinWholeScreen(bool on);

// Gobliins 2 for two players at one computer: two mice, two pointers, each
// player has a goblin of their own. The game itself knows one pointer and one
// goblin in charge; whoever moves or clicks gets both for that moment.
class TwoMice {
public:
	TwoMice(GobEngine *vm);
	~TwoMice();

	/** Was the game started for two players? */
	static bool wanted();

	bool active() const { return _started; }

	// Read the mice. True when the pointer the game follows has moved.
	bool poll(MouseButtons &buttons, int16 &x, int16 &y);
	void getPos(int16 &x, int16 &y) const;
	void setPos(int16 x, int16 y);

	// The picture the game wants its pointer to have.
	void setCursor(const byte *data, int width, int height, int hotspotX, int hotspotY);
	void setVisible(bool visible) { _visible = visible; }
	// Before and after the game's picture goes to the screen.
	void beforeScreen();
	void afterScreen();

	void paused(bool pause);
	// The game has taken the click; the button may stay down as long as it likes.
	void clickSeen() { _buttons = kMouseButtonsNone; }
	// For looking around (temporary): go to the level after or before this one.
	void jump(int by) { _jump = by; }
	void toggleWholeScreen();
	// The game is asking the players what to do next.
	void atHotspots(bool there) { _atHotspots = there; }

private:
	struct Pointer {
		unsigned long long device;
		bool known;
		float x, y;
		uint32 moved; // when
		Common::Array<byte> sprite;
		int width, height, hotspotX, hotspotY;
		int drawnX, drawnY, drawnW, drawnH; // what is on the screen now
	};

	GobEngine *_vm;
	bool _started;
	bool _test;
	bool _visible;
	bool _parked;
	int _focus;
	Pointer _pointers[2];
	MouseButtons _buttons;
	Common::Array<TwoMiceRaw> _pending;
	uint32 _startTime;
	uint32 _lastShot;
	int _shots;
	Common::Array<TwoMiceRaw> _script; // device = time in ms
	uint _scriptAt;
	bool _atHotspots;
	bool _levelSeen;
	uint32 _downTime;
	int _jump;
	bool _wholeScreen;
	Common::String _archive; // the game's files to change to, once the level is left

	void focus(int player);
	bool inLevel() const;
	bool goblinFree(int goblin) const;
	void takeGoblin(int goblin);
	void own();
	void jumpNow();
	void takeFullscreenKey();
	void loadCursor(int16 id, int8 index);
	void drawPointer(Pointer &p, bool second);
	void fakeInput();
	void shot();
	void log(const char *format, ...) const;
};

} // End of namespace Gob

#endif // GOB_TWOMICE_H
