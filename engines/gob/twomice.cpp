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

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include "common/system.h"
#include "common/events.h"
#include "backends/keymapper/keymapper.h"
#include "backends/keymapper/keymap.h"
#include "backends/keymapper/action.h"
#include "graphics/paletteman.h"
#include "graphics/surface.h"

#include "gob/gob.h"
#include "gob/twomice.h"
#include "gob/global.h"
#include "gob/dataio.h"
#include "gob/game.h"
#include "gob/draw.h"
#include "gob/video.h"
#include "gob/inter.h"
#include "gob/hotspots.h"
#include "gob/resources.h"
#include "gob/variables.h"

namespace Gob {

// Where the game's scripts keep what matters here. All the levels of
// Gobliins 2 share one layout.
enum {
	kVarInCharge   = 5600,  // 0, 1: the goblin that obeys; 3: somebody else
	kVarInHand     = 1904,  // what the pointer carries, -1 for nothing
	kVarHeld0      = 6804,  // what each goblin holds
	kVarHeld1      = 6820,
	kVarGoblin0    = 9740,  // the goblins as the engine knows them, 40 bytes each
	kVarThird      = 9820,
	kVarThirdThere = 19140,
	kVarGoblin0X   = 244,
	kVarGoblin0Y   = 248,
	kVarGoblin1X   = 5592,
	kVarGoblin1Y   = 5596,
	kVarMap        = 252,   // 40 squares a row
	kKeyGoblin0    = 100,   // what a click on each goblin is called
	kKeyGoblin1    = 99,
	kCursorPlain   = 3,
	kCursorHolding = 4
};

TwoMice::TwoMice(GobEngine *vm) : _vm(vm), _started(false), _test(false), _visible(true), _parked(false),
	_focus(0), _buttons(kMouseButtonsNone), _startTime(0), _lastShot(0), _shots(0), _scriptAt(0),
	_atHotspots(false), _levelSeen(false), _downTime(0), _jump(0), _wholeScreen(false) {

	for (int i = 0; i < 2; i++) {
		Pointer &p = _pointers[i];
		p.device = 0;
		p.known = false;
		p.x = 160;
		p.y = 100;
		p.moved = 0;
		p.width = p.height = p.hotspotX = p.hotspotY = 0;
		p.drawnX = p.drawnY = p.drawnW = p.drawnH = 0;
	}

	const char *how = getenv("SCUMMVM_TWO_MICE");
	_test = how && !strcmp(how, "test");
	_startTime = g_system->getMillis();

	// What the mice are to do in a test: "ms,mouse,x,y,button;..."
	const char *script = getenv("SCUMMVM_TWO_MICE_SCRIPT");
	while (script && *script) {
		int ms = 0, mouse = 0, x = 0, y = 0, button = 0;
		if (sscanf(script, "%d,%d,%d,%d,%d", &ms, &mouse, &x, &y, &button) == 5) {
			TwoMiceRaw ev;
			ev.device = mouse;
			ev.dx = x;
			ev.dy = y;
			ev.button = 0;
			ev.absolute = true;
			ev.time = ms;
			_script.push_back(ev);
			if (button >= 9 && button <= 11) {
				// (A press of Escape, of ] or of [.)
				_script.back().button = button;
			} else if (button) {
				ev.button = button;
				_script.push_back(ev);
				ev.button = button + 1;
				ev.time = ms + 150;
				_script.push_back(ev);
			}
		}
		script = strchr(script, ';');
		if (script)
			script++;
	}

	_started = twoMiceWinStart(_test);
	if (_started && !_test)
		takeFullscreenKey();
	log("two mice: %s", _started ? "on" : "not available");
}

bool TwoMice::wanted() {
	return getenv("SCUMMVM_TWO_MICE") != nullptr;
}

TwoMice::~TwoMice() {
	if (_parked)
		twoMiceWinPark(false);
}

void TwoMice::log(const char *format, ...) const {
	const char *path = getenv("SCUMMVM_TWO_MICE_LOG");
	if (!path)
		return;
	FILE *f = fopen(path, "a");
	if (!f)
		return;
	fprintf(f, "%7u ", (unsigned)(g_system->getMillis() - _startTime));
	va_list va;
	va_start(va, format);
	vfprintf(f, format, va);
	va_end(va);
	fputc('\n', f);
	fclose(f);
}

void TwoMice::fakeInput() {
	uint32 now = g_system->getMillis() - _startTime;
	while (_scriptAt < _script.size() && (uint32)_script[_scriptAt].time <= now) {
		const TwoMiceRaw &ev = _script[_scriptAt++];
		if (ev.button >= 9 && ev.button <= 11) {
			Common::Event key;
			key.type = Common::EVENT_KEYDOWN;
			key.kbd = ev.button == 9 ? Common::KeyState(Common::KEYCODE_ESCAPE, 27) :
				(ev.button == 10 ? Common::KeyState(Common::KEYCODE_RIGHTBRACKET, ']') : Common::KeyState(Common::KEYCODE_LEFTBRACKET, '['));
			g_system->getEventManager()->pushEvent(key);
			key.type = Common::EVENT_KEYUP;
			g_system->getEventManager()->pushEvent(key);
			continue;
		}
		_pending.push_back(ev);
	}
}

// The game is in one of its levels, waiting for the players, with both
// goblins there to be clicked.
bool TwoMice::inLevel() const {
	if (!_atHotspots || !_vm->_inter || !_vm->_inter->_variables || !_vm->_game || !_vm->_game->_hotspots)
		return false;
	if (!_vm->_game->_curTotFile.hasPrefixIgnoreCase("gob"))
		return false;
	return _vm->_game->_hotspots->isAsking(kKeyGoblin0, kKeyGoblin1);
}

// The same things the game checks before a click on a goblin puts him in
// charge.
bool TwoMice::goblinFree(int goblin) const {
	int base = kVarGoblin0 + 40 * goblin;
	if (READ_VARO_UINT8(base + 3) != 100 || READ_VARO_UINT8(base + 6) != 0)
		return false;
	int32 x = (int32)READ_VARO_UINT32(goblin ? kVarGoblin1X : kVarGoblin0X);
	int32 y = (int32)READ_VARO_UINT32(goblin ? kVarGoblin1Y : kVarGoblin0Y);
	if (x < 0 || x >= 40 || y < 0 || y >= 40)
		return false;
	return READ_VARO_UINT8(kVarMap + y * 40 + x) != 20;
}

void TwoMice::loadCursor(int16 id, int8 index) {
	Draw *draw = _vm->_draw;
	if (!draw->_cursorSprites || (index * draw->_cursorWidth) >= draw->_cursorSprites->getWidth())
		return;
	Resource *resource = _vm->_game->_resources->getResource(id);
	if (!resource)
		return;
	draw->_cursorSprites->fillRect(index * draw->_cursorWidth, 0,
			index * draw->_cursorWidth + draw->_cursorWidth - 1, draw->_cursorHeight - 1, 0);
	int16 width = resource->getWidth();
	int16 height = resource->getHeight();
	draw->adjustCoords(0, &width, &height);
	_vm->_video->drawPackedSprite(resource->getData(), width, height,
			index * draw->_cursorWidth, 0, 0, *draw->_cursorSprites);
	draw->_cursorAnimLow[index] = 0;
	draw->_cursorAnimHigh[index] = 0;
	draw->_cursorAnimDelays[index] = 0;
	delete resource;
}

// What the game does itself when a goblin is clicked, without his little
// show: he is the one in charge and the pointer carries what he holds.
void TwoMice::takeGoblin(int goblin) {
	WRITE_VARO_UINT8(kVarGoblin0 + 17, goblin == 0 ? 1 : 0);
	WRITE_VARO_UINT8(kVarGoblin0 + 40 + 17, goblin == 1 ? 1 : 0);
	WRITE_VARO_UINT32(kVarInCharge, goblin);
	if (READ_VARO_UINT32(kVarThirdThere) == 1)
		WRITE_VARO_UINT8(kVarThird + 16, 6);
	int32 held = (int32)READ_VARO_UINT32(goblin ? kVarHeld1 : kVarHeld0);
	WRITE_VARO_UINT32(kVarInHand, held);
	WRITE_VARO_UINT32(5092, 0);
	WRITE_VARO_UINT32(5252, 0);
	WRITE_VARO_UINT32(5096, 0);
	WRITE_VARO_UINT32(5256, 0);
	for (int i = 0; i < 3; i++)
		loadCursor(held != -1 ? kCursorHolding : kCursorPlain, i);
	_vm->_draw->_showCursor = 3;
	log("goblin %d in charge, holding %d", goblin, (int)held);
}

// The goblin in charge is the one of the player whose pointer the game
// follows, whenever the game would let him be picked.
void TwoMice::own() {
	if (_atHotspots)
		_levelSeen = inLevel();
	if (!_pointers[1].known || !inLevel())
		return;
	uint32 inCharge = READ_VARO_UINT32(kVarInCharge);
	if (inCharge > 1 || (int)inCharge == _focus)
		return;
	if (goblinFree(_focus))
		takeGoblin(_focus);
}

// Leave this level for another the way an exit does: the name of the level
// to go to, and the sign that the goblins are on their way out.
// Alt+Enter is taken away from the backend: its full screen is a window of
// exactly the size of the screen, which some systems then drive in another
// way, and the picture can stay black. The key comes to the game instead.
void TwoMice::takeFullscreenKey() {
	Common::Keymapper *keymapper = g_system->getEventManager()->getKeymapper();
	Common::Keymap *keymap = keymapper ? keymapper->getKeymap("sdl-graphics") : nullptr;
	if (!keymap)
		return;
	const Common::Keymap::ActionArray &actions = keymap->getActions();
	for (uint i = 0; i < actions.size(); i++) {
		if (!strcmp(actions[i]->id, "FULS")) {
			keymap->unregisterMapping(actions[i]);
			break;
		}
	}
}

void TwoMice::toggleWholeScreen() {
	if (_test)
		return;
	_wholeScreen = !_wholeScreen;
	twoMiceWinWholeScreen(_wholeScreen);
	log("whole screen %d", (int)_wholeScreen);
}

void TwoMice::jumpNow() {
	int by = _jump;
	_jump = 0;
	// (Only where it was asked for: it is no way to play the game.)
	if (!getenv("SCUMMVM_TWO_MICE_JUMP"))
		return;
	if (!_atHotspots || !_vm->_inter || !_vm->_inter->_variables || !_vm->_game)
		return;
	const Common::String &tot = _vm->_game->_curTotFile;
	if (!tot.hasPrefixIgnoreCase("gob") || tot.size() < 5 || !Common::isDigit(tot[3]) || !Common::isDigit(tot[4]))
		return;
	int level = (tot[3] - '0') * 10 + (tot[4] - '0') + by;
	if (level < 0 || level > 22)
		return;
	// (The levels come in three archives; the game changes them on its
	// way from one part to the next.)
	int from = level - by;
	int partFrom = from < 4 ? 0 : (from < 14 ? 1 : 2), part = level < 4 ? 0 : (level < 14 ? 1 : 2);
	static const char *const archives[3] = { "INTRO.STK", "DISK2.STK", "DISK3.STK" };
	if (part != partFrom)
		_archive = archives[part];
	WRITE_VARO_STR(14936, Common::String::format("GOB%02d", level).c_str());
	WRITE_VARO_UINT32(7532, 0);
	WRITE_VARO_UINT32(64, 100);
	WRITE_VARO_UINT32(240, 2);
	log("jump to level %d", level);
}

void TwoMice::focus(int player) {
	if (player == _focus)
		return;
	_focus = player;
	_buttons = kMouseButtonsNone;
	log("pointer %d leads", player);
}

bool TwoMice::poll(MouseButtons &buttons, int16 &x, int16 &y) {
	TwoMiceRaw raw[256];
	int n = twoMiceWinPoll(raw, 256);
	for (int i = 0; i < n; i++)
		_pending.push_back(raw[i]);
	fakeInput();
	shot();

	// Alt+Enter: not the system's full screen (a picture that goes black
	// while the mouse is held in it is a trap), but the same window without
	// its frame, as large as the screen it is on.
	if (!_test && g_system->getFeatureState(OSystem::kFeatureFullscreenMode)) {
		g_system->beginGFXTransaction();
		g_system->setFeatureState(OSystem::kFeatureFullscreenMode, false);
		g_system->endGFXTransaction();
		_wholeScreen = !_wholeScreen;
		twoMiceWinWholeScreen(_wholeScreen);
		log("whole screen %d", (int)_wholeScreen);
	}

	bool here = _test || twoMiceWinActive();
	if (!_test) {
		if (here || _parked)
			twoMiceWinPark(here);
		_parked = here;
	}
	if (!here) {
		_pending.clear();
		_buttons = kMouseButtonsNone;
		buttons = _buttons;
		return false;
	}

	uint32 now = g_system->getMillis();
	float scale = (float)_vm->_width / (float)twoMiceWinGameWidth();
	bool moved = false;
	uint done = 0;
	for (; done < _pending.size(); done++) {
		const TwoMiceRaw &ev = _pending[done];
		int player = -1;
		for (int i = 0; i < 2; i++)
			if (_pointers[i].known && _pointers[i].device == ev.device)
				player = i;

		if (ev.button == 0) {
			// (Until a mouse has clicked, any mouse moves the pointer.)
			int who = player >= 0 ? player : (_pointers[0].known ? -1 : 0);
			if (who < 0)
				continue;
			Pointer &p = _pointers[who];
			if (ev.absolute) {
				p.x = ev.dx;
				p.y = ev.dy;
			} else {
				p.x += ev.dx * scale;
				p.y += ev.dy * scale;
			}
			p.x = CLIP<float>(p.x, 0, _vm->_width - 1);
			p.y = CLIP<float>(p.y, 0, _vm->_height - 1);
			p.moved = now;
			if (who == _focus) {
				moved = true;
			} else if (_buttons == kMouseButtonsNone && now - _pointers[_focus].moved > 300) {
				// The other player's mouse is resting: the game may look
				// at what this one points at.
				focus(who);
				moved = true;
			}
			continue;
		}

		bool down = ev.button == 1 || ev.button == 3;
		MouseButtons bit = ev.button <= 2 ? kMouseButtonsLeft : kMouseButtonsRight;
		if (player < 0) {
			if (!down)
				continue;
			if (!_pointers[0].known) {
				_pointers[0].device = ev.device;
				_pointers[0].known = true;
				player = 0;
				log("mouse %llx is player 1", ev.device);
			} else if (!_pointers[1].known) {
				// The second mouse to click is the second player; this
				// click only says so.
				Pointer &p = _pointers[1];
				p.device = ev.device;
				p.known = true;
				p.x = _vm->_width / 2;
				p.y = _vm->_height / 2;
				p.sprite = _pointers[0].sprite;
				p.width = _pointers[0].width;
				p.height = _pointers[0].height;
				p.hotspotX = _pointers[0].hotspotX;
				p.hotspotY = _pointers[0].hotspotY;
				log("mouse %llx is player 2", ev.device);
				continue;
			} else {
				continue;
			}
		}

		if (down) {
			if (player != _focus) {
				if (_buttons != kMouseButtonsNone)
					continue;
				focus(player);
				moved = true;
			}
			_pointers[player].moved = now;
			_buttons = (MouseButtons)((uint32)_buttons | (uint32)bit);
			_downTime = now;
		} else {
			if (player != _focus)
				continue;
			// (The game must have the time to notice the press.)
			if (_buttons != kMouseButtonsNone && now - _downTime < 100)
				break;
			_buttons = (MouseButtons)((uint32)_buttons & ~(uint32)bit);
		}
	}
	if (done > 0)
		_pending.erase(_pending.begin(), _pending.begin() + done);

	own();
	if (_jump)
		jumpNow();
	if (!_archive.empty() && _vm->_game && !_vm->_game->_curTotFile.hasPrefixIgnoreCase("gob")) {
		_vm->_dataIO->closeArchive(true);
		_vm->_dataIO->openArchive(_archive, true);
		if (_vm->_inter && _vm->_inter->_variables)
			WRITE_VARO_STR(1924, _archive.c_str());
		log("archive %s", _archive.c_str());
		_archive.clear();
	}

	buttons = _buttons;
	x = (int16)_pointers[_focus].x;
	y = (int16)_pointers[_focus].y;
	return moved;
}

void TwoMice::getPos(int16 &x, int16 &y) const {
	x = (int16)_pointers[_focus].x;
	y = (int16)_pointers[_focus].y;
}

void TwoMice::setPos(int16 x, int16 y) {
	_pointers[_focus].x = x;
	_pointers[_focus].y = y;
}

void TwoMice::setCursor(const byte *data, int width, int height, int hotspotX, int hotspotY) {
	for (int i = 0; i < 2; i++) {
		Pointer &p = _pointers[i];
		if (i != _focus && !p.sprite.empty())
			continue;
		p.sprite.resize(width * height);
		memcpy(&p.sprite[0], data, width * height);
		p.width = width;
		p.height = height;
		p.hotspotX = hotspotX;
		p.hotspotY = hotspotY;
	}
}

void TwoMice::beforeScreen() {
	// What was under the pointers goes back.
	for (int i = 0; i < 2; i++) {
		Pointer &p = _pointers[i];
		if (p.drawnW > 0)
			_vm->_video->dirtyRectsAdd(p.drawnX + _vm->_video->_scrollOffsetX, p.drawnY + _vm->_video->_scrollOffsetY,
					p.drawnX + _vm->_video->_scrollOffsetX + p.drawnW - 1, p.drawnY + _vm->_video->_scrollOffsetY + p.drawnH - 1);
		p.drawnW = p.drawnH = 0;
	}
}

void TwoMice::drawPointer(Pointer &p, bool second) {
	SurfacePtr screen = _vm->_global->_primarySurfDesc;
	if (!screen || p.sprite.empty() || _vm->getPixelFormat().bytesPerPixel != 1)
		return;
	int left = (int)p.x - p.hotspotX, top = (int)p.y - p.hotspotY;
	int x0 = MAX(left, 0), y0 = MAX(top, 0);
	int x1 = MIN<int>(left + p.width, MIN<int>(_vm->_width, screen->getWidth() - _vm->_video->_scrollOffsetX));
	int y1 = MIN<int>(top + p.height, MIN<int>(_vm->_height, screen->getHeight() - _vm->_video->_scrollOffsetY));
	if (x1 <= x0 || y1 <= y0)
		return;
	int w = x1 - x0, h = y1 - y0;
	// The second player's pointer has colours of its own: the nearest the
	// palette has to the first one's with red and blue changed over.
	byte colours[256];
	if (second) {
		byte palette[768];
		bool looked[256];
		g_system->getPaletteManager()->grabPalette(palette, 0, 256);
		memset(looked, 0, sizeof(looked));
		for (uint i = 0; i < p.sprite.size(); i++) {
			byte c = p.sprite[i];
			if (!c || looked[c])
				continue;
			looked[c] = true;
			int r = palette[c * 3 + 2], g = palette[c * 3 + 1], b = palette[c * 3];
			int best = c, bestDistance = 0x7FFFFFFF;
			for (int j = 1; j < 256; j++) {
				int dr = palette[j * 3] - r, dg = palette[j * 3 + 1] - g, db = palette[j * 3 + 2] - b;
				int distance = dr * dr + dg * dg + db * db;
				if (distance < bestDistance) {
					bestDistance = distance;
					best = j;
				}
			}
			colours[c] = best;
		}
	}
	Common::Array<byte> picture;
	picture.resize(w * h);
	for (int y = 0; y < h; y++) {
		const byte *under = screen->getData(x0 + _vm->_video->_scrollOffsetX, y0 + y + _vm->_video->_scrollOffsetY);
		const byte *over = &p.sprite[(y0 + y - top) * p.width + (x0 - left)];
		for (int x = 0; x < w; x++)
			picture[y * w + x] = over[x] ? (second ? colours[over[x]] : over[x]) : under[x];
	}
	g_system->copyRectToScreen(&picture[0], w, x0 + _vm->_video->_screenDeltaX, y0 + _vm->_video->_screenDeltaY, w, h);
	p.drawnX = x0;
	p.drawnY = y0;
	p.drawnW = w;
	p.drawnH = h;
}

void TwoMice::afterScreen() {
	if (!_visible)
		return;
	// The one the game follows goes on top.
	int other = 1 - _focus;
	if (_pointers[other].known)
		drawPointer(_pointers[other], other == 1);
	drawPointer(_pointers[_focus], _focus == 1);
}

void TwoMice::paused(bool pause) {
	if (pause) {
		if (_parked)
			twoMiceWinPark(false);
		_parked = false;
	} else {
		TwoMiceRaw raw[256];
		while (twoMiceWinPoll(raw, 256) == 256) {
		}
		_pending.clear();
		_buttons = kMouseButtonsNone;
	}
}

// A picture of the screen now and then (tests).
void TwoMice::shot() {
	const char *dir = getenv("SCUMMVM_TWO_MICE_SHOT");
	if (!dir)
		return;
	const char *every = getenv("SCUMMVM_TWO_MICE_SHOT_EVERY");
	uint32 step = every ? atoi(every) : 1000;
	uint32 now = g_system->getMillis();
	if (now - _lastShot < step)
		return;
	_lastShot = now;
	Graphics::Surface *screen = g_system->lockScreen();
	if (!screen)
		return;
	if (screen->format.bytesPerPixel == 1) {
		byte palette[768];
		g_system->getPaletteManager()->grabPalette(palette, 0, 256);
		char path[600];
		snprintf(path, sizeof(path), "%s/%04d-%06u.ppm", dir, _shots++, (unsigned)(now - _startTime));
		FILE *f = fopen(path, "wb");
		if (f) {
			fprintf(f, "P6\n%d %d\n255\n", screen->w, screen->h);
			for (int y = 0; y < screen->h; y++) {
				const byte *row = (const byte *)screen->getBasePtr(0, y);
				for (int x = 0; x < screen->w; x++)
					fwrite(palette + row[x] * 3, 1, 3, f);
			}
			fclose(f);
		}
	}
	g_system->unlockScreen();
	if (_vm->_inter && _vm->_inter->_variables)
		log("state: tot %s in charge %d held %d/%d in hand %d busy %d/%d pointers %d,%d %d,%d level %d", _vm->_game->_curTotFile.c_str(),
			(int)READ_VARO_UINT32(kVarInCharge), (int)READ_VARO_UINT32(kVarHeld0), (int)READ_VARO_UINT32(kVarHeld1),
			(int)READ_VARO_UINT32(kVarInHand), (int)READ_VARO_UINT32(1896), (int)READ_VARO_UINT32(5628),
			(int)_pointers[0].x, (int)_pointers[0].y, (int)_pointers[1].x, (int)_pointers[1].y, (int)_levelSeen);
}

} // End of namespace Gob
