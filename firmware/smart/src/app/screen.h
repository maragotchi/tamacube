// The panel: the Smart's 128x128 picture drawn 3x in the middle, with the border chosen for it and the battery icon round it, or over the
// whole panel (Settings > Stretch to fit). A task on core 0 draws it after every step of the game (35 a second) that changed it. The same
// task polls the keys and the touch screen, and reads the battery.
#pragma once
#include <Arduino_GFX_Library.h>
#include <board_push.h>

extern BoardPanel *gfx;  // everything below goes out in the direction of the panel's own refresh, the picture at its pace (board_pace.h)

bool screenBegin();      // panel init, buffers; false when out of memory
void screenStartTask();  // starts the renderer / input task
// The panel is one task's at a time. A menu, or a screen of the start-up, takes it: true returns once the renderer is off it, a few
// milliseconds at most, and from then on whoever has it calls inputPoll() (and boardMeterStep) itself. False: the renderer has it again and
// draws the whole panel.
void screenSetMenuOpen(bool open);
bool screenMenuOpen();
// While the game sleeps the panel is off and the task stops, input polling included (the caller of screenSetAsleep polls instead).
void screenSetAsleep(bool asleep);
bool screenAsleepDone();  // the panel is off and the task has stopped
void screenMessage(const char *text);      // a line of text on a black panel
void screenCapturePicture(uint16_t *out);  // the 128x128 picture on the panel, as RGB565
bool screenInPicture(int x, int y);        // panel coordinates: is this on the picture, not on the frame round it?
bool screenStretched();                    // the picture over the whole panel: one setting for every app (the Tamagotchi app's "stretch")
void screenSetStretched(bool on);          // from the menu, while it has the panel
void screenApplyDirection();               // turns the panel the way boardRotationFlipped() says; what is on it has to be drawn again
void screenSetPace(uint32_t frameMs, bool skipIfUnchanged);  // testing: the least time between pictures (0: every step of the game), and whether to send repeats

// The picture is drawn from a copy the game's core takes when a step is done, not from live memory (which drew black lines). Testing: off
// draws from live memory as before. Not saved: on at every start.
void screenSetFrameSnapshot(bool on);
bool screenFrameSnapshot();

struct ScreenStats {
  uint32_t frames, drawn, renderUs, pictureUs;  // pictures made, those sent to the panel, the time of the last of each
  uint32_t snapWaitUs, snapMisses;              // the last wait for the frame copy; how often none came in time
  uint32_t behindUs, behindMostUs;              // by how much the latest column of a picture was behind its turn (board_pace.h): the last one, the worst
};
ScreenStats screenStats();
const uint16_t *screenPicture();  // the last 128x128 picture made, RGB565
TaskHandle_t screenTask();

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
