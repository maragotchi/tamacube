// Mods people add themselves: files in /mods on the card (mod_file.h, docs/MODS.md), small changes to a game made in memory as it starts.
// Beside the two that are part of the firmware (TamaBoard's board_mods.h). For the colour games from the Plus Color to the m!x, and the
// Meets, On and Some.
//
// What keeps them harmless: a mod only goes into the very game it was made for; all of them together have MOD_BUDGET and never take the
// memory the game and the menu need; the game's file never gets their bytes (cardModsPage); the game's file is copied before its first mod;
// and after a crash with mods in the game they are switched off.
#pragma once
#include <Arduino.h>

#include "mod_file.h"

constexpr int CARD_MODS_MAX = 8;
struct CardMod {
  char file[64];  // "/mods/My mod.tmod"
  char name[28], author[28], about[48], version[12];
  uint8_t sha[32];
  uint32_t id, bytes, cost;  // id: the file's content; cost: of the running game's memory
  ModFit fit;                // for the running game
  bool on, inUse;            // switched on; in the running game now
  bool crashed;              // switched off because the device crashed with it, and not switched on again since
  char clash[28];            // MOD_CLASHES: the name of the mod in the game that changes the same bytes; "" when it is the game that differs
};

// Once the game is in memory (E->ovl) and before anything runs from it. Tells the card part to keep the game's own bytes.
void cardModsStart();
// The game has other mods in it than when it last ran: it has to start with a reset, its saved moment may stand in changed code.
bool cardModsChanged();

// The 4 KB page of the game that is about to be written to the card (or compared with it), with the game's own bytes where a mod has
// changed them. `page` itself when no mod is in it; nullptr: the card could not be read, try again later.
const uint8_t *cardModsPage(size_t offset, const uint8_t *page);

// The list, for the menu and the web page. It reads the files: cardModsList looks again, cardModAt gives what was found.
int cardModsList();
const CardMod *cardModAt(int i);
const char *cardModProblem(const CardMod &m);  // why it is not in the running game, in a few words; nullptr: nothing is wrong
// Switches one on or off. nullptr: done; else why not, for the player.
const char *cardModSwitch(int i, bool on);
bool cardModsRestartWanted();  // the running game would start with other mods than it has now
void cardModsRestart();        // saves and starts it again
// After cardModsStart: when it has just switched mods off because the device crashed with them, a message says so, until a key is
// pressed or a minute has gone by. The game does not run yet.
void cardModsCrashMessage();
const char *cardModsCrashedWith();  // their names, versions and ids, for the crash log; "" when there were none

// "*3...", "*4..." and "*5" over the serial port (docs/SERIAL.md). True: it was one of them.
bool cardModsCommand(const char *rest);
