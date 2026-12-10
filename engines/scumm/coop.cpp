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

#include "common/debug.h"
#include "common/textconsole.h"

#include "scumm/actor.h"
#include "scumm/coop.h"
#include "scumm/coop_dott.h"
#include "scumm/coop_net.h"
#include "scumm/object.h"
#include "scumm/resource.h"
#include "scumm/scumm.h"
#include "scumm/verbs.h"

namespace Scumm {

// Every change is one record: type, index, value, one more byte.
enum {
	kCoopVar = 'V',
	kCoopBit = 'B',
	kCoopState = 'S',
	kCoopOwner = 'O',
	kCoopClass = 'C',
	kCoopRecord = 8
};

// The portraits that switch to Bernard, Laverne and Hoagie.
static const int kCoopFirstKidVerb = 103;

Coop *Coop::create(ScummEngine *vm) {
	const char *mode = coopNetSetting("SCUMMVM_COOP");
	if (!mode || !*mode)
		return nullptr;
	if (vm->_game.id != GID_TENTACLE) {
		warning("Coop: only Day of the Tentacle is known");
		return nullptr;
	}
	const char *kidText = coopNetSetting("SCUMMVM_COOP_KID");
	const char *portText = coopNetSetting("SCUMMVM_COOP_PORT");
	bool host = (mode[0] == 'h' || mode[0] == 'H');
	int kid = kidText ? atoi(kidText) : (host ? 3 : 1);
	int port = portText ? atoi(portText) : 18474;
	if (kid < 1 || kid > 3)
		kid = host ? 3 : 1;
	if (!coopNetInit(host, port)) {
		warning("Coop: cannot open port %d", port);
		return nullptr;
	}
	debug(0, "Coop: %s on port %d, staying with actor %d", host ? "hosting" : "joining", port, kid);
	return new Coop(vm, kid);
}

Coop::Coop(ScummEngine *vm, int kid) : _vm(vm), _kid(kid), _linked(false), _log(false), _test(0), _ticks(0), _linkedTicks(0) {
	_log = coopNetSetting("SCUMMVM_COOP_LOG") != nullptr;
	const char *test = coopNetSetting("SCUMMVM_COOP_TEST");
	_test = test ? atoi(test) : 0;
	_vars = kCoopDottVars;
	_numVars = ARRAYSIZE(kCoopDottVars);
	_bits = kCoopDottBits;
	_numBits = ARRAYSIZE(kCoopDottBits);
	_invRoom.resize(_vm->_numGlobalObjects);
	for (uint i = 0; i < _invRoom.size(); i++)
		_invRoom[i] = 0;
}

bool Coop::bit(int i) const {
	return (_vm->_bitVars[i >> 3] & (1 << (i & 7))) != 0;
}

bool Coop::inInventory(int obj) const {
	for (int i = 0; i < _vm->_numInventory; i++) {
		if (_vm->_inventory[i] == obj)
			return true;
	}
	return false;
}

void Coop::noteInventory(int obj, int room) {
	if (obj >= 0 && obj < (int)_invRoom.size())
		_invRoom[obj] = (byte)room;
}

void Coop::put(byte type, uint16 index, uint32 value, byte extra) {
	byte rec[kCoopRecord];
	rec[0] = type;
	rec[1] = extra;
	WRITE_LE_UINT16(rec + 2, index);
	WRITE_LE_UINT32(rec + 4, value);
	for (int i = 0; i < kCoopRecord; i++)
		_out.push_back(rec[i]);
}

// Take the world as it is now for what the other copy has.
void Coop::snapshot() {
	int n = _vm->_numGlobalObjects;
	_seenVars.resize(_numVars);
	_seenBits.resize(_numBits);
	_seenState.resize(n);
	_seenOwner.resize(n);
	_seenClass.resize(n);
	for (int i = 0; i < _numVars; i++)
		_seenVars[i] = _vm->_scummVars[_vars[i]];
	for (int i = 0; i < _numBits; i++)
		_seenBits[i] = bit(_bits[i]);
	for (int i = 0; i < n; i++) {
		_seenState[i] = _vm->_objectStateTable[i];
		_seenOwner[i] = _vm->_objectOwnerTable[i];
		_seenClass[i] = _vm->_classData[i];
	}
}

// The whole world, for a copy that has just joined.
void Coop::sendAll() {
	int n = _vm->_numGlobalObjects;
	for (int i = 0; i < _numVars; i++)
		put(kCoopVar, _vars[i], (uint32)_vm->_scummVars[_vars[i]]);
	for (int i = 0; i < _numBits; i++)
		put(kCoopBit, _bits[i], bit(_bits[i]));
	for (int i = 1; i < n; i++) {
		put(kCoopState, i, _vm->_objectStateTable[i]);
		put(kCoopClass, i, _vm->_classData[i]);
		put(kCoopOwner, i, _vm->_objectOwnerTable[i], inInventory(i) ? _invRoom[i] : 0);
	}
}

void Coop::sendChanges() {
	int n = _vm->_numGlobalObjects;
	for (int i = 0; i < _numVars; i++) {
		int32 v = _vm->_scummVars[_vars[i]];
		if (v != _seenVars[i]) {
			_seenVars[i] = v;
			put(kCoopVar, _vars[i], (uint32)v);
		}
	}
	for (int i = 0; i < _numBits; i++) {
		byte v = bit(_bits[i]);
		if (v != _seenBits[i]) {
			_seenBits[i] = v;
			put(kCoopBit, _bits[i], v);
		}
	}
	for (int i = 1; i < n; i++) {
		if (_vm->_objectStateTable[i] != _seenState[i]) {
			_seenState[i] = _vm->_objectStateTable[i];
			put(kCoopState, i, _seenState[i]);
		}
		if (_vm->_classData[i] != _seenClass[i]) {
			_seenClass[i] = _vm->_classData[i];
			put(kCoopClass, i, _seenClass[i]);
		}
		if (_vm->_objectOwnerTable[i] != _seenOwner[i]) {
			_seenOwner[i] = _vm->_objectOwnerTable[i];
			put(kCoopOwner, i, _seenOwner[i], inInventory(i) ? _invRoom[i] : 0);
		}
	}
}

// Take over what the other copy changed. Returns how much of it was used.
int Coop::apply(const byte *p, int len) {
	int used = 0;
	bool redraw = false;
	bool inventory = false;
	int n = _vm->_numGlobalObjects;

	while (len - used >= kCoopRecord) {
		byte type = p[0];
		byte extra = p[1];
		int index = READ_LE_UINT16(p + 2);
		uint32 value = READ_LE_UINT32(p + 4);
		p += kCoopRecord;
		used += kCoopRecord;

		switch (type) {
		case kCoopVar:
			for (int i = 0; i < _numVars; i++) {
				if (_vars[i] == index) {
					_vm->_scummVars[index] = (int32)value;
					_seenVars[i] = (int32)value;
					break;
				}
			}
			break;
		case kCoopBit:
			for (int i = 0; i < _numBits; i++) {
				if (_bits[i] == index) {
					if (value)
						_vm->_bitVars[index >> 3] |= (1 << (index & 7));
					else
						_vm->_bitVars[index >> 3] &= ~(1 << (index & 7));
					_seenBits[i] = value ? 1 : 0;
					break;
				}
			}
			break;
		case kCoopState:
			if (index > 0 && index < n && _vm->_objectStateTable[index] != (byte)value) {
				_vm->_objectStateTable[index] = (byte)value;
				_seenState[index] = (byte)value;
				// Something in the room we are looking at changed.
				if (_vm->getObjectIndex(index) != -1)
					redraw = true;
			}
			break;
		case kCoopClass:
			if (index > 0 && index < n) {
				_vm->_classData[index] = value;
				_seenClass[index] = value;
			}
			break;
		case kCoopOwner:
			if (index > 0 && index < n && _vm->_objectOwnerTable[index] != (byte)value) {
				bool have = inInventory(index);
				if (extra && !have) {
					// It went into somebody's pocket over there.
					_vm->addObjectToInventory(index, extra);
					if (_log)
						debug(0, "Coop: object %d (from room %d) arrives, owner %d", index, extra, (int)value);
				} else if (!extra && have) {
					// It left the inventory over there.
					_vm->clearOwnerOf(index);
				}
				_vm->_objectOwnerTable[index] = (byte)value;
				_seenOwner[index] = (byte)value;
				inventory = true;
				if (_vm->getObjectIndex(index) != -1)
					redraw = true;
			}
			break;
		default:
			warning("Coop: unknown record %d", type);
			break;
		}
	}

	if (redraw) {
		_vm->_bgNeedsRedraw = true;
		_vm->_fullRedraw = true;
	}
	if (inventory && _vm->vm.cutSceneStackPointer == 0)
		_vm->runInventoryScript(0);
	return used;
}

void Coop::receive() {
	byte buf[4096];
	int n;
	while ((n = coopNetRecv(buf, sizeof(buf))) > 0) {
		for (int i = 0; i < n; i++)
			_in.push_back(buf[i]);
	}
	if (_in.size() >= kCoopRecord) {
		int used = apply(&_in[0], _in.size());
		Common::Array<byte> rest;
		for (uint i = used; i < _in.size(); i++)
			rest.push_back(_in[i]);
		_in = rest;
	}
}

// Whatever the story or the player did, this copy plays one kid. When
// another one has been given control and ours can be switched to (the game
// shows their portrait), press that portrait.
void Coop::stayWithKid() {
	if (_vm->VAR(_vm->VAR_EGO) == _kid)
		return;
	if (_vm->vm.cutSceneStackPointer != 0 || _vm->_userPut <= 0)
		return;
	int verb = kCoopFirstKidVerb + _kid - 1;
	int slot = _vm->getVerbSlot(verb, 0);
	if (slot == 0 || _vm->_verbs[slot].curmode != 1)
		return;
	debug(0, "Coop: back to actor %d", _kid);
	_vm->runInputScript(kVerbClickArea, verb, 1);
}

void Coop::tick() {
	if (coopNetPoll()) {
		debug(0, "Coop: the other copy is here");
		_linked = true;
		_in.clear();
		_out.clear();
		snapshot();
		sendAll();
	}
	if (_linked && !coopNetConnected()) {
		debug(0, "Coop: the other copy is gone");
		_linked = false;
	}
	if (_linked) {
		receive();
		sendChanges();
		if (!_out.empty()) {
			coopNetSend(&_out[0], _out.size());
			_out.clear();
		}
	}
	stayWithKid();
	if (_log || _test)
		selfTest();
}

// SCUMMVM_COOP_LOG: say now and then where this copy is. SCUMMVM_COOP_TEST=n:
// a while after the copies met, hand the n-th thing our kid carries to the
// next kid, as the Chron-O-John would.
void Coop::selfTest() {
	_ticks++;
	if (_linked)
		_linkedTicks++;
	if (_log && _ticks % 75 == 0) {
		int count[4] = { 0, 0, 0, 0 };
		for (int i = 0; i < _vm->_numInventory; i++) {
			int obj = _vm->_inventory[i];
			if (obj && _vm->getOwner(obj) >= 1 && _vm->getOwner(obj) <= 3)
				count[_vm->getOwner(obj)]++;
		}
		debug(0, "Coop: kid %d tick %d room %d ego %d cutscene %d input %d linked %d carried %d/%d/%d", _kid, _ticks, _vm->_currentRoom,
			_vm->VAR(_vm->VAR_EGO), _vm->vm.cutSceneStackPointer, _vm->_userPut, _linked, count[1], count[2], count[3]);
	}
	if (_test > 0 && _linkedTicks == 150) {
		int obj = _vm->findInventory(_kid, _test);
		int to = _kid == 3 ? 1 : 3;
		if (obj) {
			debug(0, "Coop: test: object %d goes from actor %d to actor %d", obj, _kid, to);
			_vm->setOwnerOf(obj, to);
		} else {
			debug(0, "Coop: test: actor %d carries nothing to hand over", _kid);
		}
	}
}

} // End of namespace Scumm
