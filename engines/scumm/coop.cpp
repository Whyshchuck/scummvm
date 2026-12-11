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

#include "common/config-manager.h"
#include "common/debug.h"
#include "common/events.h"
#include "common/file.h"
#include "common/memstream.h"
#include "common/savefile.h"
#include "common/system.h"
#include "common/textconsole.h"

#include "audio/mixer.h"

#include "scumm/actor.h"
#include "scumm/coop.h"
#include "scumm/coop_dott.h"
#include "scumm/coop_net.h"
#include "scumm/coop_win.h"
#include "scumm/gfx.h"
#include "scumm/music.h"
#include "scumm/object.h"
#include "scumm/resource.h"
#include "scumm/scumm.h"
#include "scumm/verbs.h"

namespace Scumm {

// Every change is one record: type, one byte, index, value. Some are
// followed by as many bytes as the value says.
enum {
	kCoopKid = 'K',     // value: the kid this copy stays with
	kCoopGame = 'L',    // followed by a saved game
	kCoopVar = 'V',
	kCoopBit = 'B',
	kCoopState = 'S',
	kCoopClass = 'C',
	kCoopOwner = 'O',   // byte: the owner; the object is in no inventory
	kCoopCarried = 'I', // byte: the owner; followed by the inventory object
	kCoopName = 'N',    // followed by the object's new name
	kCoopMouse = 'M',   // value: the mouse this copy listens to
	kCoopTyping = 'F',  // this copy has the keyboard now
	kCoopQuit = 'Q',
	kCoopView = 'W',    // value: what the window shows now (from the host)
	kCoopAskMenu = 'm', // to the host: open the game's menu
	kCoopMusic = 'U',   // this copy's music is the one to hear now
	kCoopScene = 'G',   // our kid finds what was sent; followed by what they say
	kCoopPlace = 'A',   // index: a kid; byte: the story put them there; followed by where they are
	kCoopBusy = 'b',    // value: a scene is going on in this copy (1) or not (0)
	kCoopPortrait = 'p', // index: a kid whose portrait the game has just shown
	kCoopPause = 'P',   // value: the host's menu is open (1) or shut again (0)
	kCoopRecord = 8
};

// The portraits that switch to Bernard, Laverne and Hoagie.
static const int kCoopFirstKidVerb = 103;

// Where a game that was handed over is kept before it is loaded.
static const int kCoopSlot = 98;

// What the one window shows.
enum {
	kCoopViewHost = 0, // the host's game on all of it
	kCoopViewSplit = 1 // a half each
};

// The thing that is in the Chron-O-John, and the three of them: where each
// stands, and the glow shown in it (an actor the game keeps for effects).
static const int kCoopVarInJohn = 212;
static const int kCoopGlowActor = 5;
static const struct {
	int room, object, x, y, costume;
} kCoopJohns[3] = {
	{ 29, 217, 242, 111, 143 },
	{ 11, 51, 367, 88, 58 },
	{ 57, 591, 248, 100, 299 }
};

static bool coopIsJohn(int obj) {
	return obj == kCoopJohns[0].object || obj == kCoopJohns[1].object || obj == kCoopJohns[2].object;
}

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
	return new Coop(vm, host, kid);
}

Coop::Coop(ScummEngine *vm, bool host, int kid) : _vm(vm), _host(host), _kid(kid), _peerKid(0), _linked(false), _together(false),
		_loading(false), _johnChanged(false), _split(false), _injecting(false), _layout(kCoopLayoutNone), _view(kCoopViewHost), _mouseX(160), _mouseY(100),
		_mouse(0), _peerMouse(0), _lastClicker(0), _keyboard(host), _shift(false), _lastKid(kid), _reloading(false), _menu(false), _paused(false), _active(false), _fakeTicks(0), _peerBusy(false), _busySent(false), _portraitSent(), _movedPending(false), _menuRefused(0), _finale(false), _solo(false), _pauseSent(false), _scene(0), _sceneWait(0), _holding(0), _sceneX(0), _sceneY(0), _sceneRoom(0), _sceneFacing(0), _music(host), _room(0), _settling(0), _log(false), _test(0), _ticks(0), _togetherTicks(0) {
	_vars = kCoopDottVars;
	_numVars = ARRAYSIZE(kCoopDottVars);
	_bits = kCoopDottBits;
	_numBits = ARRAYSIZE(kCoopDottBits);
	_log = coopNetSetting("SCUMMVM_COOP_LOG") != nullptr;
	const char *test = coopNetSetting("SCUMMVM_COOP_TEST");
	_test = test ? atoi(test) : 0;
	_split = coopNetSetting("SCUMMVM_COOP_SPLIT") != nullptr && coopWinStart(_host);
	if (_split && !_host) {
		// Until the game is handed over, this copy is neither seen nor heard.
		_vm->_mixer->muteSoundType(Audio::Mixer::kPlainSoundType, true);
		_vm->_mixer->muteSoundType(Audio::Mixer::kSFXSoundType, true);
		_vm->_mixer->muteSoundType(Audio::Mixer::kSpeechSoundType, true);
	}
}

bool Coop::bit(int i) const {
	return (_vm->_bitVars[i >> 3] & (1 << (i & 7))) != 0;
}

int Coop::inventorySlot(int obj) const {
	for (int i = 0; i < _vm->_numInventory; i++) {
		if (_vm->_inventory[i] == obj)
			return i;
	}
	return -1;
}

// The game shows this kid's portrait: they can be switched to.
bool Coop::portraitShown(int kid) const {
	int slot = _vm->getVerbSlot(kCoopFirstKidVerb + kid - 1, 0);
	return slot != 0 && _vm->_verbs[slot].curmode == 1;
}

// The story has made a kid available in the other copy (Laverne let out of
// the tree, say): the portrait to switch to them belongs here as well.
void Coop::showPortrait(int kid) {
	// (Nobody has a portrait of the kid they are playing.)
	if (kid == _vm->VAR(_vm->VAR_EGO))
		return;
	for (int i = 1; i < _vm->_numVerbs; i++) {
		VerbSlot &verb = _vm->_verbs[i];
		if (verb.verbid != kCoopFirstKidVerb + kid - 1 || verb.curmode == 1)
			continue;
		verb.curmode = 1;
		// (Put away for a scene, it comes back shown.)
		if (verb.saveid == 0)
			_vm->drawVerb(i, 0);
		if (_log)
			debug(0, "Coop: the portrait of kid %d is shown here too", kid);
	}
}

void Coop::sendPortraits() {
	for (int kid = 1; kid <= 3; kid++) {
		bool shown = portraitShown(kid);
		if (shown && !_portraitSent[kid])
			put(kCoopPortrait, kid, 1);
		_portraitSent[kid] = shown;
	}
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

// Who owns an object now. When somebody carries it, the object itself goes
// along: the other copy may never have picked it up.
void Coop::putOwner(int obj) {
	byte owner = _vm->_objectOwnerTable[obj];
	int slot = inventorySlot(obj);
	const byte *data = (slot >= 0) ? _vm->getResourceAddress(rtInventory, slot) : nullptr;
	if (!data) {
		put(kCoopOwner, obj, 0, owner);
		return;
	}
	uint32 size = _vm->getResourceSize(rtInventory, slot);
	put(kCoopCarried, obj, size, owner);
	for (uint32 i = 0; i < size; i++)
		_out.push_back(data[i]);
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
	_seenNames.clear();
	for (int i = 0; i < _vm->_numNewNames; i++) {
		if (_vm->_newNames[i])
			_seenNames[_vm->_newNames[i]] = nameOf(i);
	}
	for (int kid = 1; kid <= 3; kid++)
		_seenKid[kid] = kidPlace(kid);
}

// Where a kid is. Each copy moves its own kid about, and the story moves
// any of them now and then; the other copy has to know, or a game saved
// here would put them back where they were long ago.
CoopPlace Coop::kidPlace(int kid) const {
	Actor *a = _vm->derefActor(kid, "Coop::kidPlace");
	CoopPlace place;
	place.room = a->getRoom();
	place.x = a->getPos().x;
	place.y = a->getPos().y;
	place.facing = a->getFacing();
	place.costume = a->_costume;
	return place;
}

void Coop::placeKid(int kid, const CoopPlace &place) {
	Actor *a = _vm->derefActor(kid, "Coop::placeKid");
	if (place.costume && a->_costume != place.costume)
		a->setActorCostume(place.costume);
	a->putActor(place.x, place.y, place.room);
	if (a->_costume && a->getFacing() != place.facing)
		a->setDirection(place.facing);
}

void Coop::sendKids() {
	for (int kid = 1; kid <= 3; kid++) {
		CoopPlace now = kidPlace(kid);
		if (now == _seenKid[kid])
			continue;
		bool theirs = (kid == _peerKid && kid != _kid);
		// The other player's kid is theirs to move. Only the story moves
		// them here: that counts when it takes them to another room.
		if (theirs && now.room == _seenKid[kid].room)
			continue;
		_seenKid[kid] = now;
		byte rec[10];
		WRITE_LE_UINT16(rec, now.room);
		WRITE_LE_UINT16(rec + 2, (uint16)now.x);
		WRITE_LE_UINT16(rec + 4, (uint16)now.y);
		WRITE_LE_UINT16(rec + 6, now.facing);
		WRITE_LE_UINT16(rec + 8, now.costume);
		put(kCoopPlace, kid, sizeof(rec), theirs ? 1 : 0);
		for (uint i = 0; i < sizeof(rec); i++)
			_out.push_back(rec[i]);
		if (theirs)
			debug(0, "Coop: the story takes actor %d to room %d", kid, now.room);
	}
}

// The story took our kid to another room, in a scene the other copy played.
void Coop::movedByStory() {
	if (_loading || _scene || _vm->vm.cutSceneStackPointer != 0 || _vm->_userPut <= 0 || _vm->VAR(_vm->VAR_EGO) != _kid)
		return;
	_movedPending = false;
	debug(0, "Coop: the story took actor %d to room %d", _kid, _moved.room);
	Actor *a = _vm->derefActor(_kid, "Coop::movedByStory");
	_vm->_sentenceNum = 0;
	a->stopActorMoving();
	placeKid(_kid, _moved);
	_vm->actorFollowCamera(_kid);
}

// The name an object was given, as the game keeps it.
Common::String Coop::nameOf(int slot) const {
	const byte *p = _vm->getResourceAddress(rtObjectName, slot);
	return p ? Common::String((const char *)p, _vm->resStrLen(p)) : Common::String();
}

void Coop::setName(int obj, const Common::String &name) {
	for (int i = 0; i < _vm->_numNewNames; i++) {
		if (_vm->_newNames[i] == obj) {
			_vm->_res->nukeResource(rtObjectName, i);
			_vm->_newNames[i] = 0;
			break;
		}
	}
	for (int i = 0; i < _vm->_numNewNames; i++) {
		if (_vm->_newNames[i] == 0) {
			_vm->loadPtrToResource(rtObjectName, i, (const byte *)name.c_str());
			_vm->_newNames[i] = obj;
			return;
		}
	}
	warning("Coop: no room for the new name of object %d", obj);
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
			putOwner(i);
		}
	}
	// New names. (Every Chron-O-John is named by the copy it is in.)
	for (int i = 0; i < _vm->_numNewNames; i++) {
		int obj = _vm->_newNames[i];
		if (!obj || coopIsJohn(obj))
			continue;
		Common::String name = nameOf(i);
		if (!_seenNames.contains(obj) || _seenNames[obj] != name) {
			_seenNames[obj] = name;
			put(kCoopName, obj, name.size());
			for (uint c = 0; c < name.size(); c++)
				_out.push_back((byte)name[c]);
		}
	}
}

// The host can give its game to the other copy when nothing is going on and
// the other copy's kid is one of those the player can choose now.
bool Coop::canHandOver() const {
	if (!_peerKid || _vm->_saveLoadFlag != 0 || _vm->_currentRoom == 0)
		return false;
	if (_vm->vm.cutSceneStackPointer != 0 || _vm->_userPut <= 0)
		return false;
	int ego = _vm->VAR(_vm->VAR_EGO);
	if (ego == _peerKid)
		return portraitShown(_kid);
	return portraitShown(_peerKid);
}

void Coop::handOver() {
	Common::MemoryWriteStreamDynamic game(DisposeAfterUse::YES);
	if (!_vm->saveState(&game)) {
		warning("Coop: the game could not be handed over");
		return;
	}
	uint32 size = (uint32)game.size();
	debug(0, "Coop: handing the game over (%u bytes)", size);
	put(kCoopGame, 0, size);
	const byte *data = game.getData();
	for (uint32 i = 0; i < size; i++)
		_out.push_back(data[i]);
	snapshot();
	_together = true;
	_solo = false;
	_peerBusy = false;
	// Whoever played until now keeps their mouse.
	_mouse = _lastClicker;
	if (_mouse)
		put(kCoopMouse, 0, _mouse);
}

void Coop::takeOver(const byte *data, uint32 size) {
	Common::String name;
	Common::SeekableWriteStream *out = _vm->openSaveFileForWriting(kCoopSlot, false, name);
	if (!out) {
		warning("Coop: no room to keep the game that was handed over");
		return;
	}
	out->write(data, size);
	out->finalize();
	delete out;
	debug(0, "Coop: taking the game over (%u bytes)", size);
	_vm->requestLoad(kCoopSlot);
	_loading = true;
}

// Take over what the other copy changed. Returns how much of it was used.
int Coop::apply(const byte *p, int len) {
	int used = 0;
	bool redraw = false;
	bool inventory = false;
	int n = _vm->_numGlobalObjects;

	// (While a game is being loaded, the rest has to wait: it comes after.)
	while (!_loading && !_holding && len - used >= kCoopRecord) {
		byte type = p[0];
		byte extra = p[1];
		int index = READ_LE_UINT16(p + 2);
		uint32 value = READ_LE_UINT32(p + 4);
		uint32 more = (type == kCoopGame || type == kCoopCarried || type == kCoopName || type == kCoopScene || type == kCoopPlace) ? value : 0;
		if ((uint32)(len - used - kCoopRecord) < more)
			break;
		const byte *data = p + kCoopRecord;
		p += kCoopRecord + more;
		used += kCoopRecord + more;

		if (type == kCoopKid) {
			_peerKid = (int)value;
			continue;
		}
		if (type == kCoopMouse) {
			// (The host says which mouse is whose.)
			if (extra)
				_mouse = value;
			else
				_peerMouse = value;
			debug(0, "Coop: mouse %u is %s", value, extra ? "ours" : "theirs");
			continue;
		}
		if (type == kCoopTyping) {
			_keyboard = false;
			continue;
		}
		if (type == kCoopAskMenu) {
			if (_host && !_menu) {
				key(0x74, true);
				key(0x74, false);
			}
			continue;
		}
		if (type == kCoopMusic) {
			if (!_finale)
				_music = false;
			continue;
		}
		if (type == kCoopBusy) {
			_peerBusy = value != 0;
			if (_log)
				debug(0, "Coop: the other copy is %s", _peerBusy ? "in a scene" : "free");
			continue;
		}
		if (type == kCoopPortrait) {
			if (index >= 1 && index <= 3)
				showPortrait(index);
			continue;
		}
		if (type == kCoopPlace) {
			if (_together && index >= 1 && index <= 3 && more == 10) {
				CoopPlace place;
				place.room = READ_LE_UINT16(data);
				place.x = (int16)READ_LE_UINT16(data + 2);
				place.y = (int16)READ_LE_UINT16(data + 4);
				place.facing = READ_LE_UINT16(data + 6);
				place.costume = READ_LE_UINT16(data + 8);
				if (index != _kid) {
					placeKid(index, place);
					_seenKid[index] = place;
				} else if (extra) {
					// The story took our kid somewhere else, over there.
					_moved = place;
					_movedPending = true;
				}
			}
			continue;
		}
		if (type == kCoopScene) {
			_sceneLine = Common::String((const char *)data, more);
			_scene = 1;
			continue;
		}
		if (type == kCoopPause) {
			_paused = value != 0;
			continue;
		}
		if (type == kCoopView) {
			if (!_host)
				_view = (int)value;
			continue;
		}
		if (type == kCoopQuit) {
			coopWinPark(false);
			Engine::quitGame();
			continue;
		}
		if (type == kCoopGame) {
			// (To the host it comes when the end of the game began over
			// there: the host goes on with it, alone.)
			if (!_host || extra) {
				takeOver(data, more);
				_paused = false;
			}
			if (_host && extra) {
				_finale = true;
				_music = true;
				debug(0, "Coop: the end of the game began over there; it goes on here");
			}
			continue;
		}
		if (!_together)
			continue;

		switch (type) {
		case kCoopVar:
			for (int i = 0; i < _numVars; i++) {
				if (_vars[i] == index) {
					if (index == kCoopVarInJohn && _vm->_scummVars[index] != (int32)value)
						_johnChanged = true;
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
		case kCoopCarried:
			if (index > 0 && index < n) {
				bool have = inventorySlot(index) >= 0;
				if (type == kCoopCarried && !have) {
					// It went into somebody's pocket over there.
					int slot = _vm->getInventorySlot();
					_vm->_inventory[slot] = index;
					byte *dst = _vm->_res->createResource(rtInventory, slot, more);
					memcpy(dst, data, more);
					if (_log)
						debug(0, "Coop: object %d arrives, owner %d", index, extra);
				} else if (type == kCoopOwner && have) {
					// It left the inventory over there.
					_vm->clearOwnerOf(index);
				}
				_vm->_objectOwnerTable[index] = extra;
				_seenOwner[index] = extra;
				inventory = true;
				if (_vm->getObjectIndex(index) != -1)
					redraw = true;
			}
			break;
		case kCoopName:
			if (index > 0 && index < n) {
				Common::String name((const char *)data, more);
				setName(index, name);
				_seenNames[index] = name;
				inventory = true;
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
	byte buf[16384];
	int n;
	while ((n = coopNetRecv(buf, sizeof(buf))) > 0)
		_in.push_back(Common::Array<byte>(buf, n));
	if (_in.size() >= kCoopRecord) {
		uint used = apply(&_in[0], _in.size());
		if (used) {
			Common::Array<byte> rest;
			if (used < _in.size())
				rest = Common::Array<byte>(&_in[used], _in.size() - used);
			_in = rest;
		}
	}
}

// The other copy put something into the Chron-O-John, or took it out. Do
// here what the game's own scripts do where that happens: name all three
// after what is in them, and light or darken the one we are looking at.
void Coop::chronOJohnChanged() {
	int item = _vm->_scummVars[kCoopVarInJohn];
	// "(name of the object in variable 212) in toilet"
	static const char full[] = { (char)0xFF, 0x06, (char)0xD4, 0x00, ' ', 'i', 'n', ' ', 't', 'o', 'i', 'l', 'e', 't' };
	for (int i = 0; i < 3; i++) {
		setName(kCoopJohns[i].object, item ? Common::String(full, sizeof(full)) : Common::String("toilet"));

		if (kCoopJohns[i].room != _vm->_currentRoom)
			continue;
		Actor *a = _vm->derefActor(kCoopGlowActor, "Coop::chronOJohnChanged");
		bool glowing = a->isInCurrentRoom() && a->_costume == kCoopJohns[i].costume;
		if (item && !glowing) {
			// (The game uses this actor for other effects as well.)
			if (a->isInCurrentRoom())
				continue;
			a->initActor(0);
			a->setActorCostume(kCoopJohns[i].costume);
			a->_ignoreBoxes = 1;
			a->_forceClip = 0;
			a->setScale(255, 255);
			a->putActor(kCoopJohns[i].x, kCoopJohns[i].y, kCoopJohns[i].room);
			a->animateActor(250);
			a->animateActor(6);
		} else if (!item && glowing) {
			a->putActor(0, 0, 0);
		}
	}
	if (_vm->vm.cutSceneStackPointer == 0)
		_vm->runInventoryScript(0);
}

// SCUMMVM_COOP_SHOT=path: write what is on the game screen now and then.
void Coop::screenshot() {
	const char *path = coopNetSetting("SCUMMVM_COOP_SHOT");
	const char *everyText = coopNetSetting("SCUMMVM_COOP_SHOT_EVERY");
	int every = everyText ? atoi(everyText) : 50;
	if (!path || every < 1 || _ticks % every != 0)
		return;
	VirtScreen *vs = &_vm->_virtscr[kMainVirtScreen];
	Common::DumpFile f;
	if (!f.open(Common::Path(Common::String::format("%s-%d-%04d.ppm", path, _kid, _ticks), Common::Path::kNativeSeparator)))
		return;
	Common::String head = Common::String::format("P6\n%d %d\n255\n", _vm->_screenWidth, vs->h);
	f.write(head.c_str(), head.size());
	for (int y = 0; y < vs->h; y++) {
		const byte *row = vs->getPixels(0, y);
		for (int x = 0; x < _vm->_screenWidth; x++)
			f.write(&_vm->_currentPalette[row[x] * 3], 3);
	}
	f.close();
}

// The first time a thing is sent to another kid, the game shows the sender
// flushing it and then the other kid finding it. When the other kid is the
// other player's, that half of the scene belongs on their half of the
// screen: this copy leaves it out and tells the other copy to play it.
static const int kCoopSendScript = 112;

// The end of the game: this script takes the portraits away and the three
// kids go on as one. From there it is one game on one screen again, as it
// was before the kids were parted: the host's.
static const int kCoopFinaleScript = 30;

bool Coop::sceneElsewhere(int actor) const {
	return _together && actor == _peerKid && _vm->currentScriptSlotIs(kCoopSendScript);
}

bool Coop::talkElsewhere(int actor, const byte *line) {
	if (!sceneElsewhere(actor))
		return false;
	uint32 size = _vm->resStrLen(line);
	put(kCoopScene, actor, size);
	for (uint32 i = 0; i < size; i++)
		_out.push_back(line[i]);
	debug(0, "Coop: actor %d finds it on the other half", actor);
	return true;
}

// Our kid finds what the other player sent: at the Chron-O-John, as the game
// has it.
void Coop::playScene() {
	static const struct { int x, y, room; } where[4] = { { 0, 0, 0 }, { 249, 139, 29 }, { 223, 129, 57 }, { 354, 112, 11 } };
	if (_loading || _kid < 1 || _kid > 3) {
		_scene = 0;
		return;
	}
	Actor *a = _vm->derefActor(_kid, "Coop::playScene");
	switch (_scene) {
	case 1:
		// (When the player is free.)
		if (_vm->vm.cutSceneStackPointer != 0 || _vm->_userPut <= 0 || _vm->VAR(_vm->VAR_EGO) != _kid || _vm->VAR(_vm->VAR_HAVE_MSG))
			return;
		debug(0, "Coop: actor %d finds what was sent", _kid);
		_vm->_sentenceNum = 0;
		a->stopActorMoving();
		// (Afterwards they are back where they were, as in the game.)
		_sceneX = a->getPos().x;
		_sceneY = a->getPos().y;
		_sceneRoom = a->getRoom();
		_sceneFacing = a->getFacing();
		a->putActor(where[_kid].x, where[_kid].y, where[_kid].room);
		a->animateActor(251);
		_vm->actorFollowCamera(_kid);
		_sceneWait = 3;
		_scene = 2;
		break;
	case 2:
		if (--_sceneWait > 0)
			return;
		_vm->_actorToPrintStrFor = _kid;
		_vm->_string[0].loadDefault();
		_vm->actorTalk((const byte *)_sceneLine.c_str());
		_sceneWait = 3;
		_scene = 3;
		break;
	case 3:
		if (--_sceneWait > 0 || _vm->VAR(_vm->VAR_HAVE_MSG))
			return;
		a->animateActor(9);
		_sceneWait = 10;
		_scene = 4;
		break;
	default:
		if (--_sceneWait > 0)
			return;
		a->animateActor(3);
		a->putActor(_sceneX, _sceneY, _sceneRoom);
		a->setDirection(_sceneFacing);
		_vm->actorFollowCamera(_kid);
		_scene = 0;
		break;
	}
}

// Each copy plays a kid of its own. The player may switch to the kid nobody
// plays, but never to the other player's. When the story gives control to
// that one, or both players picked the same, go back as soon as the game
// shows the portrait to press.
void Coop::stayWithKid() {
	int ego = _vm->VAR(_vm->VAR_EGO);
	if (_finale || _vm->vm.cutSceneStackPointer != 0 || _vm->_userPut <= 0)
		return;
	bool taken = _together && ego == _peerKid && (_kid != _peerKid || !_host);
	if (ego >= 1 && ego <= 3 && ego != _kid && !taken && (_together || ego == _kid)) {
		// The player took the kid that was free.
		_lastKid = _kid;
		_kid = ego;
		put(kCoopKid, 0, _kid);
		debug(0, "Coop: now playing actor %d", _kid);
		return;
	}
	if (ego == _kid && !taken)
		return;
	int back = (_kid != _peerKid) ? _kid : _lastKid;
	if (back == ego || back == _peerKid || !portraitShown(back))
		return;
	debug(0, "Coop: back to actor %d", back);
	_kid = back;
	put(kCoopKid, 0, _kid);
	_vm->runInputScript(kVerbClickArea, kCoopFirstKidVerb + back - 1, 1);
}

// The portrait of the other player's kid switches to nobody. (With something
// to give in hand it still sends that to them.)
bool Coop::blocksVerb(int clickArea, int verb) const {
	if (!_together || _finale || clickArea != kVerbClickArea || verb != kCoopFirstKidVerb + _peerKid - 1)
		return false;
	bool giving = _vm->_scummVars[139] == 4 && _vm->_scummVars[142] != 0;
	return !giving;
}

// What is seen is decided in one place, by the host: its own game on the
// whole window until the other copy plays along, then a half each. The
// other copy shows itself where it is told to.
void Coop::updateLayout() {
	if (_host) {
		int view = (_together && !_menu && !_finale) ? kCoopViewSplit : kCoopViewHost;
		if (view != _view) {
			_view = view;
			put(kCoopView, 0, _view);
		}
	}
	if (_host) {
		static const char *const names[4] = { "", "Bernard", "Laverne", "Hoagie" };
		const char *ask = "click with your mouse";
		coopWinDecor(_view == kCoopViewSplit, names[_kid & 3], names[_peerKid & 3],
			(_together && !_mouse) ? ask : "", (_together && _mouse && !_peerMouse) ? ask :
				(_menuRefused > _vm->_system->getMillis() ? "F5 when this scene is over" : ""));
	}
	int want;
	if (_view == kCoopViewSplit)
		want = _host ? kCoopLayoutLeft : kCoopLayoutRight;
	else
		want = _host ? kCoopLayoutWhole : kCoopLayoutHidden;
	if ((want != _layout || !coopWinStill()) && coopWinLayout(want)) {
		if (want != _layout)
			debug(0, "Coop: view %d", want);
		_layout = want;
	}
}

void Coop::key(int vk, bool down) {
	if (vk == 0x10 || vk == 0xA0 || vk == 0xA1) {
		_shift = down;
		return;
	}
	Common::KeyCode code = Common::KEYCODE_INVALID;
	uint16 ascii = 0;
	if (vk >= 'A' && vk <= 'Z') {
		code = (Common::KeyCode)(Common::KEYCODE_a + (vk - 'A'));
		ascii = (_shift ? 'A' : 'a') + (vk - 'A');
	} else if (vk >= '0' && vk <= '9') {
		code = (Common::KeyCode)(Common::KEYCODE_0 + (vk - '0'));
		ascii = vk;
	} else if (vk >= 0x70 && vk <= 0x78) { // F1 - F9
		code = (Common::KeyCode)(Common::KEYCODE_F1 + (vk - 0x70));
		ascii = Common::ASCII_F1 + (vk - 0x70);
	} else {
		switch (vk) {
		case 0x1B: code = Common::KEYCODE_ESCAPE; ascii = 27; break;
		case 0x0D: code = Common::KEYCODE_RETURN; ascii = 13; break;
		case 0x20: code = Common::KEYCODE_SPACE; ascii = 32; break;
		case 0x08: code = Common::KEYCODE_BACKSPACE; ascii = 8; break;
		case 0xBE: code = Common::KEYCODE_PERIOD; ascii = '.'; break;
		case 0xBC: code = Common::KEYCODE_COMMA; ascii = ','; break;
		case 0x25: code = Common::KEYCODE_LEFT; break;
		case 0x26: code = Common::KEYCODE_UP; break;
		case 0x27: code = Common::KEYCODE_RIGHT; break;
		case 0x28: code = Common::KEYCODE_DOWN; break;
		default: return;
		}
	}
	// A game saved while the other copy is in the middle of a scene would
	// have half of that scene in it: the menu waits for the scene to end.
	if (code == Common::KEYCODE_F5 && _host && _together && !_finale && _peerBusy) {
		if (down) {
			_menuRefused = _vm->_system->getMillis() + 3000;
			debug(0, "Coop: no menu while the other copy is in a scene");
		}
		return;
	}
	// F5 is the game's own menu. There is one, the host's, for both players.
	if (code == Common::KEYCODE_F5 && !_host) {
		if (down)
			put(kCoopAskMenu, 0, 0);
		return;
	}
	Common::Event ev;
	ev.type = down ? Common::EVENT_KEYDOWN : Common::EVENT_KEYUP;
	ev.kbd = Common::KeyState(code, ascii, _shift ? Common::KBD_SHIFT : 0);
	_injecting = true;
	_vm->parseEvent(ev);
	_injecting = false;
}

// A saved game was loaded here. On the host that is the players' doing
// (from the menu, or when the game was started): the other copy has to get
// it, as it did the first time.
// The other copy stands still while the host has its menu open, plays the
// end of the game, or has loaded a game that is not handed over yet.
void Coop::updatePause() {
	if (!_host)
		return;
	bool pause = _menu || _finale || _solo;
	if (pause != _pauseSent) {
		_pauseSent = pause;
		put(kCoopPause, 0, pause ? 1 : 0);
	}
}

void Coop::gameLoaded() {
	// (The game itself keeps its state aside for the length of some scenes
	// and takes it back afterwards: that is nobody's saved game.)
	if (_vm->_saveTemporaryState) {
		_holding = 0;
		return;
	}
	// (Nor is the game the other copy gave us.)
	if (_loading)
		return;
	if (_host) {
		_reloading = true;
		_finale = false;
	}
}

// The game put its state aside, to take it back after a scene. What the
// other copy changes meanwhile would be lost with that: it has to wait.
void Coop::stateKeptAside() {
	_holding = 900;
}

void Coop::flush() {
	if (_linked && !_out.empty())
		coopNetSend(&_out[0], _out.size());
	_out.clear();
}

// Read the mice and the keyboard: ours moves our pointer, the rest is the
// other copy's business.
void Coop::pollInput() {
	if (!_split)
		return;
	// The menu takes the whole window, and the other copy waits.
	if (_host)
		_menu = _vm->_mainMenuIsActive;
	updatePause();
	updateLayout();
	// (While the menu is open the engine does not take its turns.)
	if (_menu)
		flush();
	bool active = coopWinActive();
	if (active != _active) {
		_active = active;
		debug(0, "Coop: the window is %s", active ? "in front" : "not in front");
	}
	coopWinPark(active);
	CoopRaw raw[128];
	int n = coopWinPoll(raw, 128);
	if (coopWinTest())
		n = fakeInput(raw);
	bool seen = _host || (_together && !_loading);
	if (!active || !seen)
		return;

	bool moved = false;
	float scale = 320.0f / coopWinGameWidth();
	for (int i = 0; i < n; i++) {
		const CoopRaw &r = raw[i];
		if (r.key) {
			if (r.key == 0x79 && r.keyDown) { // F10: both copies leave
				put(kCoopQuit, 0, 0);
				if (!_out.empty())
					coopNetSend(&_out[0], _out.size());
				coopWinPark(false);
				Engine::quitGame();
				return;
			}
			if (_paused)
				continue;
			if (r.key == 0x74 && _host) { // F5 is for the host whoever types
				if (!_menu)
					key(r.key, r.keyDown);
				continue;
			}
			if (_keyboard || _menu || _finale)
				key(r.key, r.keyDown);
			continue;
		}
		uint32 device = (uint32)r.device;
		if (_paused)
			continue;
		// (In the menu any mouse will do, and when there is one game again.)
		if (_together && !_menu && !_finale) {
			// The first mouse to click is the host's, the next one the other
			// copy's. (Both copies hear every mouse: one has to decide.)
			if (_host && r.button == 1) {
				if (!_mouse && device != _peerMouse) {
					_mouse = device;
					put(kCoopMouse, 0, _mouse);
					debug(0, "Coop: mouse %u is ours", _mouse);
				} else if (!_peerMouse && device != _mouse) {
					_peerMouse = device;
					put(kCoopMouse, 0, _peerMouse, 1);
					debug(0, "Coop: mouse %u is theirs", _peerMouse);
				}
			}
			if (!_mouse || device != _mouse)
				continue;
			// (Nothing to click while our kid is shown finding something.)
			if (_scene > 1 && r.button)
				continue;
		}
		if (r.dx || r.dy) {
			_mouseX = CLIP<float>(_mouseX + r.dx * scale, 0, _vm->_screenWidth - 1);
			_mouseY = CLIP<float>(_mouseY + r.dy * scale, 0, _vm->_screenHeight - 1);
			moved = true;
		}
		if (r.button) {
			if (moved) {
				_vm->_system->warpMouse((int)_mouseX, (int)_mouseY);
				moved = false;
			}
			static const Common::EventType types[5] = { Common::EVENT_INVALID, Common::EVENT_LBUTTONDOWN, Common::EVENT_LBUTTONUP,
				Common::EVENT_RBUTTONDOWN, Common::EVENT_RBUTTONUP };
			Common::Event ev;
			ev.type = types[r.button];
			ev.mouse.x = (int)_mouseX;
			ev.mouse.y = (int)_mouseY;
			_injecting = true;
			_vm->parseEvent(ev);
			_injecting = false;
			if (r.button == 1) {
				_lastClicker = device;
				// Whoever clicked last has the keyboard.
				if (!_keyboard && _together) {
					_keyboard = true;
					put(kCoopTyping, 0, 0);
				}
			}
		}
	}
	if (moved)
		_vm->_system->warpMouse((int)_mouseX, (int)_mouseY);
}

// SCUMMVM_COOP_SPLIT=test: two mice and a keyboard that are not there. Both
// copies hear the same, as they do the real ones.
int Coop::fakeInput(CoopRaw *raw) {
	int n = 0;
	if (!_together || _loading)
		return 0;
	int t = _fakeTicks++;
	memset(raw, 0, 2 * sizeof(CoopRaw));
	if (t % 100 == 0)
		debug(0, "Coop: test %d: pointer %d,%d engine %d,%d mouse %u/%u menu %d paused %d music %d paints %ld", t, (int)_mouseX, (int)_mouseY,
			_vm->_mouse.x, _vm->_mouse.y, _mouse, _peerMouse, _menu, _paused, _music, coopWinPaints());
	if (t == 100 || t == 101) {
		raw[n].device = 111;
		raw[n++].button = (t == 100) ? 1 : 2;
	} else if (t == 200 || t == 201) {
		raw[n].device = 222;
		raw[n++].button = (t == 200) ? 1 : 2;
	} else if (t >= 300 && t < 340) {
		raw[n].device = 111;
		raw[n++].dx = -9;
	} else if (t >= 400 && t < 440) {
		raw[n].device = 222;
		raw[n++].dy = 9;
	} else if (t == 450 && !_host) {
		_room = -1; // as if we had walked into another room
	} else if (t == 520 && _host) {
		_room = -1;
	} else if ((t == 600 || t == 601) && !_test) {
		raw[n].device = 5;
		raw[n].key = 0x74;
		raw[n++].keyDown = (t == 600);
	}
	return n;
}

void Coop::tick() {
	if (coopNetPoll()) {
		debug(0, "Coop: the other copy is here");
		_linked = true;
		_together = false;
		_loading = false;
		_peerKid = 0;
		_in.clear();
		_out.clear();
		put(kCoopKid, 0, _kid);
		_view = kCoopViewHost;
	}
	if (_linked && !coopNetConnected()) {
		debug(0, "Coop: the other copy is gone");
		_linked = false;
		_together = false;
		_loading = false;
		// In split screen the two are one game: it is over.
		if (_split) {
			coopWinPark(false);
			Engine::quitGame();
		}
	}
	if (_linked) {
		if (_loading && _vm->_saveLoadFlag == 0) {
			// The game that was handed over is ours now.
			_loading = false;
			snapshot();
			_together = true;
			debug(0, "Coop: playing together");
			_busySent = false;
			_movedPending = false;
			// (The game that was loaded takes a moment to find its room.)
			_settling = 60;
			if (_split) {
				_vm->_mixer->muteSoundType(Audio::Mixer::kPlainSoundType, false);
				_vm->_mixer->muteSoundType(Audio::Mixer::kSFXSoundType, false);
				_vm->_mixer->muteSoundType(Audio::Mixer::kSpeechSoundType, false);
			}
		}
		receive();
		if (_paused) {
			// The host has the menu open: stand still until it is shut.
			PauseToken pause = _vm->pauseEngine();
			while (_paused && coopNetConnected() && !_vm->shouldQuit()) {
				_vm->waitForTimer(1);
				receive();
			}
			_paused = false;
		}
		if (_reloading && _vm->_saveLoadFlag == 0) {
			// It is handed over as the first time: when the other kid
			// can be played. (A game saved near the end never is.)
			_reloading = false;
			_solo = _together;
			_together = false;
		}
		if (_together && !_finale && !_loading && _vm->isScriptRunning(kCoopFinaleScript) && !_vm->getVerbSlot(kCoopFirstKidVerb, 0)
				&& !_vm->getVerbSlot(kCoopFirstKidVerb + 1, 0) && !_vm->getVerbSlot(kCoopFirstKidVerb + 2, 0)) {
			_finale = true;
			if (_host) {
				_music = true;
				debug(0, "Coop: the end of the game: one screen from here");
			} else {
				// It began here: the host takes it from us and we are done.
				Common::MemoryWriteStreamDynamic game(DisposeAfterUse::YES);
				if (_vm->saveState(&game)) {
					uint32 size = (uint32)game.size();
					debug(0, "Coop: the end of the game: giving it to the host (%u bytes)", size);
					put(kCoopGame, 0, size, 1);
					const byte *data = game.getData();
					for (uint32 i = 0; i < size; i++)
						_out.push_back(data[i]);
					flush();
					_paused = true;
				}
			}
		}
		updatePause();
		if (_johnChanged && !_loading && _vm->vm.cutSceneStackPointer == 0) {
			_johnChanged = false;
			chronOJohnChanged();
		}
		if (_host && !_together && !_reloading && canHandOver())
			handOver();
		else if (_together && !_loading && !_reloading && !_finale) {
			sendChanges();
			// (Not while the game shows a scene it will take back.)
			if (!_holding)
				sendKids();
			if (_movedPending)
				movedByStory();
			sendPortraits();
			if (!_host) {
				bool busy = _vm->vm.cutSceneStackPointer != 0 || _vm->_userPut <= 0 || _scene != 0 || _movedPending;
				if (busy != _busySent) {
					_busySent = busy;
					put(kCoopBusy, 0, busy ? 1 : 0);
					if (_log)
						debug(0, "Coop: we are %s", busy ? "in a scene" : "free");
				}
			}
		}
		flush();
	}
	if (_holding > 0)
		_holding--;
	if (_scene)
		playScene();
	// One music at a time: that of whoever went somewhere else last.
	if (_settling > 0)
		_settling--;
	if (_together && !_loading && _vm->_currentRoom != _room) {
		if (_room != 0 && !_music && !_settling && !_finale) {
			_music = true;
			put(kCoopMusic, 0, 0);
			flush();
			debug(0, "Coop: our music now (room %d)", _vm->_currentRoom);
		}
		_room = _vm->_currentRoom;
	}
	if (_vm->_musicEngine)
		_vm->_musicEngine->setMusicVolume(_music ? ConfMan.getInt("music_volume") : 0);
	// Until the game has been handed over, the other copy has nothing to do.
	if (_host || _together)
		stayWithKid();
	_ticks++;
	screenshot();
	if (_log || _test)
		selfTest();
}

// SCUMMVM_COOP_LOG: say now and then where this copy is. SCUMMVM_COOP_TEST=n:
// a while after the copies started playing together, hand the n-th thing our
// kid carries to the other kid, as the Chron-O-John would.
void Coop::selfTest() {
	if (_together && !_loading)
		_togetherTicks++;
	if (_log && _ticks % 75 == 0) {
		int count[4] = { 0, 0, 0, 0 };
		for (int i = 0; i < _vm->_numInventory; i++) {
			int obj = _vm->_inventory[i];
			if (obj && _vm->getOwner(obj) >= 1 && _vm->getOwner(obj) <= 3)
				count[_vm->getOwner(obj)]++;
		}
		debug(0, "Coop: kid %d tick %d room %d ego %d cutscene %d input %d together %d carried %d/%d/%d", _kid, _ticks, _vm->_currentRoom,
			_vm->VAR(_vm->VAR_EGO), _vm->vm.cutSceneStackPointer, _vm->_userPut, _together, count[1], count[2], count[3]);
		Common::String mine;
		for (int i = 1; i <= count[_kid]; i++)
			mine += Common::String::format(" %d", _vm->findInventory(_kid, i));
		debug(0, "Coop: kid %d carries:%s; in the Chron-O-John: %d", _kid, mine.c_str(), _vm->_scummVars[kCoopVarInJohn]);
		debug(0, "Coop: kids at %d:%d,%d %d:%d,%d %d:%d,%d", kidPlace(1).room, kidPlace(1).x, kidPlace(1).y, kidPlace(2).room, kidPlace(2).x, kidPlace(2).y,
			kidPlace(3).room, kidPlace(3).x, kidPlace(3).y);
		debug(0, "Coop: portraits shown: %d %d %d", portraitShown(1), portraitShown(2), portraitShown(3));
	}
	if (_test == 19) {
		// The painted tree is cut down (again).
		if (_ticks == 120) {
			debug(0, "Coop: test: the tree scene starts here");
			_vm->_bitVars[12 >> 3] |= 1 << (12 & 7);
			_vm->runScript(19, 0, 0, nullptr);
		}
		return;
	}
	int john = kCoopJohns[_kid == 1 ? 0 : (_kid == 3 ? 1 : 2)].object;
	if (_test == kCoopFinaleScript) {
		if (_togetherTicks == 150) {
			debug(0, "Coop: test: the end of the game starts here");
			_vm->runScript(kCoopFinaleScript, 0, 0, nullptr);
		}
		return;
	}
	if (_test == 104 || _test == 105) {
		// As before Laverne is let out: no portrait of hers in either
		// copy; then one of them (105) shows it, as the story does.
		int slot = _vm->getVerbSlot(kCoopFirstKidVerb + 1, 0);
		if (_togetherTicks == 100 && slot) {
			_vm->_verbs[slot].curmode = 0;
			_portraitSent[2] = false;
			_test = -_test;
		}
		return;
	}
	if (_test == -105 && _togetherTicks == 250) {
		for (int i = 1; i < _vm->_numVerbs; i++)
			if (_vm->_verbs[i].verbid == kCoopFirstKidVerb + 1)
				_vm->_verbs[i].curmode = 1;
		debug(0, "Coop: test: the portrait of kid 2 is shown");
		return;
	}
	if (_test == 51) {
		// As the story does: the other player's kid ends up in another room.
		if (_togetherTicks == 150 && _peerKid)
			_vm->derefActor(_peerKid, "Coop::selfTest")->putActor(293, 132, 51);
		return;
	}
	if (_test == 1 && _host && _togetherTicks > 150 && _togetherTicks < 260 && _peerBusy && !_menuRefused) {
		// (The other copy is showing its kid find the thing just now.)
		key(0x74, true);
		key(0x74, false);
	}
	if (_test == 7) {
		// Put the first thing we carry into the Chron-O-John.
		const char *atText = coopNetSetting("SCUMMVM_COOP_TEST_AT");
		int at = atText ? atoi(atText) : 150;
		if (_togetherTicks == at) {
			int obj = _vm->findInventory(_kid, 1);
			debug(0, "Coop: test: actor %d puts object %d into the Chron-O-John", _kid, obj);
			if (obj)
				_vm->doSentence(7, obj, john);
		}
		// Then step aside, so that the Chron-O-John can be seen.
		if (_togetherTicks == at + 180) {
			Actor *ego = _vm->derefActor(_kid, "Coop::selfTest");
			ego->startWalkActor(ego->getPos().x - 90, ego->getPos().y + 10, -1);
		}
		return;
	}
	if (_test == 9) {
		// Take out whatever turns up in the Chron-O-John, after letting it
		// glow for a while, and then step aside.
		static int since = 0, taken = 0;
		if (!_vm->_scummVars[kCoopVarInJohn])
			since = 0;
		else if (!since)
			since = _togetherTicks;
		if (since && _togetherTicks > 200 && _togetherTicks - since >= 160 && _togetherTicks - taken > 120) {
			debug(0, "Coop: test: actor %d takes object %d out of the Chron-O-John", _kid, _vm->_scummVars[kCoopVarInJohn]);
			_vm->doSentence(9, john, 0);
			taken = _togetherTicks;
		}
		if (taken && _togetherTicks - taken == 90) {
			Actor *ego = _vm->derefActor(_kid, "Coop::selfTest");
			ego->startWalkActor(ego->getPos().x - 90, ego->getPos().y + 10, -1);
		}
		return;
	}
	if (_test > 0 && _togetherTicks == 150) {
		int obj = _vm->findInventory(_kid, _test);
		if (obj && _peerKid) {
			// The way the player does it: "give" it to the other kid's portrait.
			debug(0, "Coop: test: actor %d sends object %d to actor %d", _kid, obj, _peerKid);
			_vm->doSentence(18, obj, _peerKid);
		} else {
			debug(0, "Coop: test: actor %d carries nothing to hand over", _kid);
		}
	}
}

} // End of namespace Scumm
