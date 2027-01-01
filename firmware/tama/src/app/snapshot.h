// Saved games: the whole emulator state (a few hundred KB, zero-run compressed) in the "state" flash partition.
//
// Every ROM on the card gets its own place of two slots in the partition. A save is written one 4 KB flash operation per
// call so the emulation never stalls for more than a few milliseconds; a slot only counts once its header is written, which
// happens last, so a power cut in the middle just leaves the older slot as the newest valid one.
#pragma once
#include <Arduino.h>

// Finds the "state" partition. False when the partition table is wrong (nothing can be saved then).
bool snapshotInit();

// Chooses the place for the ROM with this path hash, registering it (and wiping the place) the first time it is seen.
// Four ROMs have a place at a time; a fifth takes over the oldest registration.
void snapshotSelectGame(uint32_t pathHash);
bool snapshotRenameGame(uint32_t fromHash, uint32_t toHash);  // a ROM moved on the card keeps its place; false: no place to take over
void snapshotForgetGame(uint32_t pathHash);  // a ROM that keeps no snapshot (the Meets) gives its place up

// Restores the newest valid slot into *E. False when there is none (a cold start follows).
bool snapshotLoad();

void snapshotBegin();  // starts writing a new slot; does nothing when a write is already running
void snapshotStep();   // does the next flash operation of a running write
bool snapshotBusy();
bool snapshotMayWait();  // the next step stops the game for a moment and may as well come later. Not while the state is packed (that is
                         // quick), nor once the only slot this ROM has is being written (until that is done it has no saved state)
void snapshotWipe();  // forgets this ROM's saved game

// Begin + step until the write has finished or `timeoutMs` has passed (used before a restart or power-off). True: the game as it is
// now is the newest slot.
bool snapshotSaveBlocking(uint32_t timeoutMs);

// The game as it was left, for the toy's own start menu (core/loadwatch.h, emulation.cpp): after a save that went through the newest
// slot is marked with the checksum of the ROM it was made with (romImageCrc). At the next start the mark tells that the newest slot is
// still that save and the ROM still that ROM. A slot made before this was built has no mark.
void snapshotMarkLeft(uint32_t romCrc);
bool snapshotLeftAsMarked(uint32_t romCrc);
