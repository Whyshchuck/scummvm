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
#include "common/scummsys.h"

namespace Scumm {

class ScummEngine;

/**
 * Two players, two copies of the game, one world.
 *
 * Each copy runs the whole game as usual, but stays with one of the kids.
 * Whatever a copy changes in the state of the world (the game's flags and
 * counters, what state every object is in, who owns it) is sent to the other
 * copy, which takes it over. The kids live in different centuries and do not
 * meet, so each copy only ever has to show its own part of the world.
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

	/** An object was put into the inventory, from this room. */
	void noteInventory(int obj, int room);

private:
	Coop(ScummEngine *vm, int kid);

	void snapshot();
	void sendAll();
	void sendChanges();
	void receive();
	int apply(const byte *p, int len);
	void stayWithKid();

	void put(byte type, uint16 index, uint32 value, byte extra = 0);
	bool inInventory(int obj) const;
	bool bit(int i) const;

	ScummEngine *_vm;
	int _kid;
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

	/** The room every inventory object was taken from. */
	Common::Array<byte> _invRoom;

	Common::Array<byte> _out;
	Common::Array<byte> _in;
	bool _linked;

	// For trying things out without anybody at the mouse.
	void selfTest();
	bool _log;
	int _test;
	int _ticks;
	int _linkedTicks;
};

} // End of namespace Scumm

#endif
