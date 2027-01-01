// The Pix has three touch buttons under its screen, A B C (left, middle, right), and a shutter button on top.
// On the board:
//   * the touch screen is three zones side by side, the full height of the panel: left third A, middle third B, right third C (the toy's
//     own screen is not a touch screen, so the whole glass can be its buttons);
//   * the keys A, B and C are the toy's A, B and C, as in every app: C goes back. Held alone, C opens the menu, as everywhere;
//   * all three of the toy's buttons at once (the toy heals a sick Tamagotchi that way): two fingers on the screen in two different zones
//     (the touch chip sees two fingers at most), or the board's three keys held together.
//   * the shutter is there when the toy would take a photo (the core knows: pix_photo()). In its camera views, where the toy's own B does
//     nothing, key B and the middle of the glass are the shutter. Where B has work of its own (the room, EXPLORE, a party) there is a
//     "Photo" button above the picture, and a tap on the little camera the toy itself shows at the bottom left does the same.
//     Until 24 December 2026 key C was the shutter: whoever pressed it to leave the camera took a photo, 13 s in which the toy takes no
//     button, and was back in the same view.
//   * C while a camera view starts or saves a photo is kept, and goes to the toy as soon as it looks at its buttons again.
//   * while the toy is switched off the touch chip sleeps, to save the cell: key A, B or C wakes the toy, a touch does not.
// A quick tap acts at once: a zone or key is held for the toy from the moment the finger or key goes down, and kept up for at least
// INPUT_TAP_MS so the toy (which looks at its buttons now and then, the shutter three times in a row) does not miss it.
// A, B and C are the keys as the owner sees them: the panel is mounted turned round, so the board's own A and C pins swap places (and
// swap back when the screen direction is flipped in the Tamagotchi app).
#pragma once
#include <Arduino.h>
#include <TamaBoard.h>
#include <board_menu.h>

constexpr uint32_t INPUT_MENU_HOLD_MS = MENU_OPEN_HOLD_MS;  // 1.5 s, as in every app (board_menu.h)
constexpr uint32_t INPUT_TAP_MS = 150;

void inputBegin();     // reads the screen direction; call once before polling
void inputPoll(bool touch = true);  // reads the keys and the touch screen; called by whoever has the panel (screen.h), many times a frame. false: only the keys
uint32_t inputPolls();  // how many times so far: one more means the keys have been read since
// The touch chip awake or asleep (it sleeps while the toy is switched off: the keys wake the toy, not the glass). From the renderer
// task only, as inputPoll(): the two talk to the same chip.
void inputTouchOn(bool on);
unsigned inputMask();      // what the toy should see: PIX_KEY_* bits (core.h)
unsigned inputDown();      // A, B and C as they are down at this moment, not kept down for the toy's sake
uint8_t inputPresses(int button);  // how often A, B or C (0 to 2) has gone down, a running count
bool inputSliding();       // the finger on the glass has moved since it came down: it may be drawing a slide
int inputTakeColourTap();  // a colour dot tapped since the last call (screen.h: 0..4), else -1; such a touch is no button
bool inputMenuTap(int *x, int *y);  // while a menu is open: a finger has come down since the last call, at (x, y) of the panel
RawKeys inputKeys();       // the keys as they were at the last inputPoll()
int inputZoneAt(int x);    // the PIX_KEY_ of the touch zone at panel column x
void inputSetPhoto(int photo);  // what the shutter would do now, PIX_PHOTO_* of core.h: from the loop task, after every frame
// How a photo is taken now, for the labels: B is the shutter; C goes back from the camera.
struct PhotoKeys {
  bool onB, backOnC;
  bool operator==(const PhotoKeys &) const = default;
};
PhotoKeys inputPhotoKeys();
bool inputBackKept();  // a C is kept until the toy looks at its buttons again
// Testing: behave as if the toy's buttons `mask` were held (or, << INPUT_KEYS_SHIFT, the board's keys A, B, C), or the panel touched at
// (x, y), for `ms` milliseconds.
constexpr int INPUT_KEYS_SHIFT = 4;
void inputSimulateButtons(unsigned mask, uint32_t ms);
void inputSimulateTouch(int x, int y, uint32_t ms);
