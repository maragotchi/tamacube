// Mods: optional extras on top of a game. All of them are off until the player switches one on: on the board under Settings > Mods, or on the
// web page's Mods tab, where that is called installing (webapp/js/mods.js). Each has one switch for the whole board, kept with the settings
// every app shares.
//
//   Tap to pet   A tap on the screen, and the Tamagotchi comes up to the glass to be stroked (the Tamagotchi app's petting.cpp).
//   Ezgotchi     9,999 Gotchi Points at a time, as the EZ Gotchi download paid them, for every game that has Gotchi Points.
//   Replay       The last seconds of the screen are always kept, and a circle drawn backwards on it saves ten of them as a GIF
//                (board_replay.h).
#pragma once
#include <Arduino.h>

enum BoardMod : uint8_t { MOD_TAP_TO_PET, MOD_EZGOTCHI, MOD_REPLAY, MOD_COUNT };
// On the board's Mods page: the name, and what it does in two short lines under the rows.
constexpr const char *MOD_NAMES[MOD_COUNT] = {"Tap to pet", "Ezgotchi", "Replay"};
constexpr const char *MOD_LINES[MOD_COUNT][2] = {
    {"Tap the screen to stroke your Tamagotchi.", "Plus Color, Tama-Go, Friends, Meets, On."},
    {"9,999 more Gotchi Points at a time, from", "a new row in the menu of the game."},
    {"Draw a circle backwards on the screen and", "the last 10 seconds are saved as a GIF."},
};
constexpr const char *EZGOTCHI_ROW = "Ezgotchi +9,999";  // among the running game's own rows
bool boardModOn(BoardMod mod);
void boardModSet(BoardMod mod, bool on);
uint32_t boardModsNews();  // goes up when a mod is switched: an open menu draws its page again when the web page did it

// What the mods need of the app they run in: its running game's Gotchi Points, and whether that game can be petted.
struct BoardPoints {
  uint32_t now, most;  // what the player has, and the most the game's own code lets them have
};
struct BoardModsGame {
  bool (*hasPoints)();                // a game with Gotchi Points
  bool (*points)(BoardPoints *out);   // false: they can't be told right now (the game has not started far enough)
  void (*setPoints)(uint32_t value);  // only after points() was true
  bool (*canPet)();                   // the game has the petting scene and the board a touch screen; nullptr in an app without the scene
  void (*changed)(BoardMod mod);      // a mod was switched on or off; nullptr when the app has nothing to do then
  bool (*command)(const char *rest);  // the serial commands for mods added by the player (the Tamagotchi app's card_mods.h); nullptr: none
};
void boardModsBegin(const BoardModsGame *game);

// ---- Ezgotchi: the menu's row for it ----------------------------------------------------------------------------------------------------
constexpr uint32_t EZGOTCHI_POINTS = 9999;
bool boardEzgotchiShown();                         // it is on, and this game has points
void boardEzgotchiValue(char *out, size_t size);   // what stands beside it: "12,409 G"
const char *boardEzgotchiGive();                   // B on it: a line to show when nothing could be given, else nullptr

// ---- '*' over the serial port, from the web page (docs/SERIAL.md) -------------------------------------------------------------------------
//   *       how things stand, answered with one line: [mods] pet=0 ezgotchi=1 replay=0 canpet=1 points=2410 most=99999
//   *10 *11 Tap to pet off, on        *20 *21 Ezgotchi off, on        *30 *31 Replay off, on
//   *32     saves a replay now, *33 how much is recorded and what it costs (board_replay.h)
//   *3 (alone) *4 *5  the mods added by the player, in the Tamagotchi and the Meets / On app (card_mods.cpp): answered with [mod] lines first
// The page reads only the two switches; the rest of the line is for trying things out.
// `rest` is what follows the star. Only digits: a version without mods ignores them, where letters would be commands of its own.
void boardModsCommand(const char *rest);

// ---- where a game keeps its record --------------------------------------------------------------------------------------------------------------
// The games keep the Tamagotchi's record (its kind, hunger, points ...) in RAM and copy it to a page of the flash now and then. Where in RAM
// it stands differs between versions of one game, by four bytes between the Japanese and the English iD L; so it is looked for: the place that
// looks like the page. `ram` is searched every `step` bytes; the offset of the record in it, or -1 when no place is clearly the one.
int boardFindRecord(const uint8_t *saved, int savedBytes, const uint8_t *ram, int ramBytes, int step);
