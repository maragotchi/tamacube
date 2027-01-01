// The panel: the Pix's 128 x 128 picture drawn 3x in the middle of the 480 x 480 panel, with the border chosen for it round it, or over the
// whole panel (Settings > Stretch to fit), as in the Tamagotchi and Smart apps. On the frame lie the battery icon, the toy's A, B and C under
// their touch zones, lit while held ("B Photo" and "C Back" in the toy's camera views), and above the picture a "Photo" button where the
// toy takes a photo but needs its own B (input.h). A task on core 0 draws the picture up to 38 times a second when it has changed. The same
// task polls the keys and the touch screen, and reads the battery.
#pragma once
#include <Arduino_GFX_Library.h>
#include <TamaBoard.h>
#include <board_push.h>

extern BoardPanel *gfx;  // everything below goes out in the direction of the panel's own refresh, the picture at its pace (board_pace.h)

bool screenBegin();      // panel init, buffers; false when out of memory
void screenStartTask();  // starts the renderer / input task
// The emulation's newest picture (128 x 128 RGB565): copied, so the core can go on drawing the next one at once.
void screenPresent(const uint16_t *picture);
// Pictures the display task drew since the last call (only those that brought a new picture), and the time spent drawing them.
struct ScreenDrawStats {
  uint32_t drawn, usSum, usMax;
  uint32_t sent, behindSum, behindMax;  // pictures of the toy, and by how many us the latest column of each was behind its turn (board_pace.h)
};
ScreenDrawStats screenTakeDrawStats();
// False while the last picture handed over has not been drawn yet: then making another one would be wasted work for the core's task.
bool screenWantsPicture();
// The toy switched itself off: the panel goes dark (as the toy's screen does) and the touch chip sleeps until it is on again. The
// keys are still read.
void screenSetToyOff(bool off);
bool screenToyOff();
// The display task reads the keys now instead of at its next 10 ms turn (after a light sleep, during which its turns stand still):
// inputPolls() goes up by one when it has.
void screenPollNow();
void screenRunJob(int job);  // one of survey.h's jobs, run by the renderer task; returns when it is done (minutes for the survey)
// The panel is one task's at a time. A menu, a list or a message takes it: true returns once the renderer is off it and the panel is lit, and
// from then on whoever has it calls inputPoll() (and boardMeterStep) itself. False: the renderer has it again and draws the whole panel.
void screenSetMenuOpen(bool open);
bool screenMenuOpen();
void screenMessage(const char *text, int y = 220);  // a line of text on the panel (with the renderer off it: before it runs, or menu open)
const uint16_t *screenPicture();       // the last picture drawn, RGB565
bool screenStretched();                // the picture over the whole panel: one setting for every app (the Tamagotchi app's "stretch")
// What is drawn on the border: "Photo" (the menu's "Shutter button") and A, B, C ("Buttons"). Hidden, their places work all the same. The
// setters: from the menu, while it has the panel.
bool screenShutterShown();
bool screenKeysShown();
void screenShowShutter(bool on);
void screenShowKeys(bool on);
void screenSetStretched(bool on);      // from the menu, while it has the panel
void screenApplyDirection();           // turns the panel the way boardRotationFlipped() says; what is on it has to be drawn again
// Running on the cell with no USB power (two readings in a row say so), and the last reading of the power chip.
bool screenOnBattery();
BatteryStatus screenBattery();
// Five colour dots (red, yellow, blue, white, black: the Pix colour chart's) on a bar over the top of the picture while the toy's camera
// is on. A tap on one is taken by input.cpp (inputTakeColourTap); camera.cpp then shows the camera that colour and presses the shutter.
// Panel coordinates; the row sits where the round panel is wide enough for a finger-sized pitch.
constexpr int DOT_COUNT = 5, DOT_Y = 84, DOT_PITCH = 68, DOT_RADIUS = 25, DOT_BAR_RADIUS = 33;
constexpr int screenDotX(int i) {
  return 240 + (i - 2) * DOT_PITCH;
}
void screenSetColourDots(bool on);
bool screenColourDots();
int screenDotAt(int x, int y);  // the dot a touch is for, -1 for none
bool screenPhotoButtonAt(int x, int y);  // a touch on the "Photo" button (input.cpp asks while the toy takes photos)
bool screenCameraIconAt(int x, int y);   // ... on the little camera of the toy's own picture, at its bottom left

// ---- for whoever has the panel ---------------------------------------------------------------------------------------------------------
constexpr size_t SCREEN_BAND_BYTES = 384 * 12 * 2;
uint16_t *screenBand();  // the DMA buffer everything goes to the panel through
spi_device_handle_t screenBandDevice();
// A rectangle of the panel, filled a few rows at a time (board_push.h). Everything even.
template <class Fill>
void screenFill(int x0, int y0, int w, int h, Fill fill, int step = 1) {
  boardPush(gfx, screenBandDevice(), screenBand(), SCREEN_BAND_BYTES, x0, y0, w, h, fill, step);
}
void screenPush(const uint16_t *pixels, int stride, int x0, int y0, int w, int h);  // ... from a canvas: `pixels` is the first of the rectangle
