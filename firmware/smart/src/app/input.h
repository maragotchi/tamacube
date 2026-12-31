// The Smart has one real button and a touch-sensitive screen split into four zones.
//   bit 0 bottom-right, bit 1 top-right, bit 2 top-left, bit 3 bottom-left (the Smart's key order), bit 4 the button.
// On the board the zones are the four quarters of the picture (touches that start on the black border don't count). Key A is the
// bottom-left zone, key C the bottom-right one, and key B is the button in the middle: the game gets one press of it as soon as it goes
// down. B or C held for 1.5 s opens the menu (C as in the other apps). With the game's screen off each of the three only wakes it.
// A, B and C are the keys as the owner sees them, as in the Tamagotchi app: the panel is mounted turned round, so the board's own
// A and C pins swap places (and swap back when the screen direction is flipped in that app).
// A finger moving across the picture is one of the game's swipes, at any speed, wherever it started; going to and fro it is a rub, round
// and round a circle. A tap counts at once, on the game's menu icons too, which on the toy have to be held for a third of a second.
#pragma once
#include <Arduino.h>
#include <TamaBoard.h>
#include <board_menu.h>

constexpr uint32_t INPUT_MENU_HOLD_MS = MENU_OPEN_HOLD_MS;  // 1.5 s, as in every app (board_menu.h)
constexpr unsigned INPUT_KEY_A = 1, INPUT_KEY_B = 2, INPUT_KEY_C = 4;

void inputBegin();     // reads the screen direction; call once before polling
bool inputKeyDown();   // any of the three was down at the last inputPoll()
void inputPoll(bool touch = true);  // reads the keys and the touch screen; called by whoever has the panel (screen.h), every few milliseconds. false: only the keys
unsigned inputMask();  // what the Smart's firmware should see
RawKeys inputKeys();   // the keys as they were at the last inputPoll()
bool inputMenuTap(int *x, int *y);  // while a menu is open: a finger has come down since the last call, at (x, y) of the panel
void inputInject(unsigned mask, uint32_t ms);  // testing: behave as if the game saw `mask` for `ms` milliseconds
// testing: behave as if these INPUT_KEY_ keys were held, or the panel touched at (x, y), for `ms` milliseconds
void inputSimulateKeys(unsigned keys, uint32_t ms);
void inputSimulateTouch(int x, int y, uint32_t ms);
void inputSimulateSwipe(int x0, int y0, int x1, int y1, uint32_t ms);  // testing: a finger moving from (x0, y0) to (x1, y1) in `ms`
