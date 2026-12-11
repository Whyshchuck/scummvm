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

#ifndef SCUMM_COOP_H
#define SCUMM_COOP_H

#include "common/array.h"
#include "common/hashmap.h"
#include "common/str.h"
#include "common/scummsys.h"

namespace Scumm {

class ScummEngine;
struct CoopRaw;

/** Where a kid is, and what they look like. */
struct CoopPlace {
	int room, x, y, facing, costume;
	CoopPlace() : room(0), x(0), y(0), facing(0), costume(0) {}
	bool operator==(const CoopPlace &o) const {
		return room == o.room && x == o.x && y == o.y && facing == o.facing && costume == o.costume;
	}
};

/**
 * Two players, two copies of the game, one world.
 *
 * Each copy runs the whole game as usual, but stays with one of the kids.
 * Whatever a copy changes in the state of the world (the game's flags and
 * counters, what state every object is in, who owns it) is sent to the other
 * copy, which takes it over. The kids live in different centuries and do not
 * meet, so each copy only ever has to show its own part of the world.
 *
 * The game does not start with two kids to play: the first copy (the host)
 * plays alone until the other copy's kid can be switched to. Then it hands
 * the whole game over, as a saved game, and from there on both play.
 *
 * Set up from the environment: SCUMMVM_COOP is "host" or "join",
 * SCUMMVM_COOP_KID the actor to stay with (1 Bernard, 2 Laverne, 3 Hoagie)
 * and SCUMMVM_COOP_PORT the port on this machine (default 18474).
 */
class Coop {
public:
	static Coop *create(ScummEngine *vm);

	/** Once per turn of the engine, before any script runs. */
	void tick();

	/** Before the engine looks at what the player did. */
	void pollInput();
	/** The copies read the mice and the keyboard themselves. */
	bool ownsInput() const { return _split; }
	bool injecting() const { return _injecting; }
	/** The game put its state aside for the length of a scene. */
	void stateKeptAside();
	/** The engine has just loaded a saved game. */
	void gameLoaded();
	/** The scene is going to show this actor, who is the other player's. */
	bool sceneElsewhere(int actor) const;
	/** This actor is to say a line in such a scene: it is said over there. */
	bool talkElsewhere(int actor, const byte *line);
	/** A click on a verb that must not get through: the other player's kid. */
	bool blocksVerb(int clickArea, int verb) const;

private:
	Coop(ScummEngine *vm, bool host, int kid);

	void snapshot();
	void sendChanges();
	void receive();
	int apply(const byte *p, int len);
	bool canHandOver() const;
	void handOver();
	void takeOver(const byte *data, uint32 size);
	void stayWithKid();

	// The game keeps one thing "in the Chron-O-John": it glows in all three
	// of them and any kid can take it out. The glow is put there by the
	// script of whoever puts the thing in, or when a room is entered, so a
	// copy that is told about it has to light its own Chron-O-John.
	void chronOJohnChanged();
	void setName(int obj, const Common::String &name);
	Common::String nameOf(int slot) const;
	void screenshot();

	// Split screen: where our window is, which mouse is ours, who types.
	void updateLayout();
	void key(int vk, bool down);
	/** The host is loading a saved game, to hand it over when it is there. */
	bool _reloading;
	/** The game's own menu is open (it is the host's, and it is for both). */
	bool _menu;
	/** The host has its menu open: this copy waits. */
	bool _paused;
	void flush();
	int fakeInput(CoopRaw *raw);
	bool _active;
	int _fakeTicks;
	void playScene();
	void updatePause();
	CoopPlace kidPlace(int kid) const;
	void placeKid(int kid, const CoopPlace &place);
	void sendKids();
	void movedByStory();
	void showPortrait(int kid);
	void sendPortraits();
	bool _portraitSent[4];
	CoopPlace _seenKid[4];
	CoopPlace _moved;
	/** A scene is going on in the other copy / we said so of ours. */
	bool _peerBusy, _busySent;
	bool _movedPending;
	uint32 _menuRefused;
	/** The kids are one: the game goes on in the host alone. */
	bool _finale;
	/** The host loaded a game it has not handed over yet. */
	bool _solo;
	bool _pauseSent;
	int _scene, _sceneWait;
	int _holding;
	int _sceneX, _sceneY, _sceneRoom, _sceneFacing;
	Common::String _sceneLine;
	/** Our music is the one that is heard. */
	bool _music;
	int _room;
	int _settling;
	bool _split;
	bool _injecting;
	int _layout;
	/** What the window shows: decided by the host, which owns the window. */
	int _view;
	float _mouseX, _mouseY;
	uint32 _mouse, _peerMouse, _lastClicker;
	bool _keyboard;
	bool _shift;
	/** The kid we played before the one we play now. */
	int _lastKid;

	void put(byte type, uint16 index, uint32 value, byte extra = 0);
	void putOwner(int obj);
	int inventorySlot(int obj) const;
	bool portraitShown(int kid) const;
	bool bit(int i) const;

	ScummEngine *_vm;
	bool _host;
	int _kid;
	int _peerKid;
	const uint16 *_vars;
	int _numVars;
	const uint16 *_bits;
	int _numBits;

	// What the other copy is known to have.
	Common::Array<int32> _seenVars;
	Common::Array<byte> _seenBits;
	Common::Array<byte> _seenState;
	Common::Array<byte> _seenOwner;
	Common::Array<uint32> _seenClass;
	Common::HashMap<int, Common::String> _seenNames;

	Common::Array<byte> _out;
	Common::Array<byte> _in;
	/** The other copy is there. */
	bool _linked;
	/** Both copies have the same game and tell each other what changes. */
	bool _together;
	/** The game handed over is being loaded. */
	bool _loading;
	/** What is in the Chron-O-John changed over there. */
	bool _johnChanged;

	// For trying things out without anybody at the mouse.
	void selfTest();
	bool _log;
	int _test;
	int _ticks;
	int _togetherTicks;
};

} // End of namespace Scumm

#endif
