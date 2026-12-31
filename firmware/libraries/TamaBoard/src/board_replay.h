// The Replay mod (board_mods.h), for every app: while the screen is lit the last seconds of the game's picture are kept in memory, and a circle
// drawn backwards on the touch screen saves the last ten of them as an animated GIF on the card, 384 x 384.
//
// Kept to what the board has to spare: at most twenty pictures a second, only what changed in each (replay_core.h), and the GIF is made by a
// task that everything else goes before, on the core that does not run the game. It goes to the card 2 KB at a time.
//
// Who does what: one task gives the pictures and the finger (the one that draws, or the game's loop), one writes to the card. They may be two.
#pragma once
#include <FS.h>
#include <stddef.h>
#include <stdint.h>

struct ReplayLcd;

struct BoardReplayGame {
  int cells;                      // of a picture: 128 x 128 colours, or an LCD game's dots and icons
  size_t most, least, leaveFree;  // bytes for what changes, and what has to stay free of the PSRAM
  uint16_t (*colour)(uint16_t);   // a colour game's, as RGB565; nullptr: it is that already
  void (*look)(ReplayLcd &);      // an LCD game's look; nullptr: a colour game
  void (*flash)();                // lights the frame up: the circle was seen, and again: it is on the card
  int (*open)(File *file, char *path, size_t size);  // the GIF's file, made and open. 1: done, 0: ask again, -1: the card can't be written
  bool openAside;                 // `open` may run in the GIF's task: looking through a full folder takes a while (not with 0 for an answer)
};
void boardReplayBegin(const BoardReplayGame &game);  // which game it is: before anything else, and again when that changes (not while recording)

// Now and then, by who gives the pictures: takes the memory when the mod is on and the game to be seen, and gives it back when the mod is off.
void boardReplayStep(bool on, bool seen = true);
bool boardReplayRecording();

// The picture, while the screen is lit. A colour game's 128 x 128: line n of it (a column when `turned`, else a row) begins at first + n * stride;
// `bands`: a bit for each four lines in which something changed since the last call. An LCD game's: its dots and icons.
constexpr uint32_t REPLAY_ALL_BANDS = ~0u;
void boardReplayPicture(const uint16_t *first, int stride, bool turned, uint32_t bands);
void boardReplayLcdPicture(const uint8_t *dots, int w, int h, const uint8_t *icons, int iconCount);

// The finger, as often as it is looked for: where on the panel. True once when it has drawn the circle: the GIF is being made.
bool boardReplayFinger(bool there, int x, int y, uint32_t ms);
void boardReplayNoFinger();     // the screen is dark, or somebody else's
bool boardReplayDrawing();      // it is drawing something, or did last time: no tap and no long press for the others who look at it
bool boardReplayCurving();      // ... and it looks like the beginning of that circle

// The card, by the one task that may talk to it just then: writes for a few milliseconds. Again after a rest of BOARD_REPLAY_REST_MS.
constexpr uint32_t BOARD_REPLAY_REST_MS = 8;
bool boardReplaySaving();
void boardReplayWriteStep();

void boardReplayMakeRoom(size_t wants);  // a menu needs the memory: what is kept is given up when less than that is free (not while a GIF is made)
void boardReplayStop();                  // the same, whatever is free

// ---- serial (board_mods.cpp): *32 saves now, as if a circle had been drawn, *33 prints what it costs
void boardReplaySaveNow();
void boardReplayPrint();
