// Longer things over the USB port. The apps never wait for it (TX timeout 0: a game is not held up when nobody listens), and what does not fit into its
// buffer is lost. So a picture or a file goes out in pieces, each as soon as there is room.
#pragma once
#include <Arduino.h>

// False when nobody has taken a piece for 5 seconds: the page was closed, or the cable pulled out, in the middle. The caller stops there and the game goes
// on. (Up to 0.9.11 most of these waited for good: the picture stood still and no key worked until the board was switched off by holding B.)
bool boardSerialSend(const uint8_t *data, size_t n);

// Called on every pass of an app's loop and of its menus. The USB driver (Arduino core 3.3.12) sends when the chip reports its buffer empty. Now and then
// it misses that report, and nothing started it again: the app ran on, but the web page got no answer for up to a minute, and a link over USB failed. Text
// that waits although the chip has room gets a push now.
void boardSerialTick();
extern uint32_t boardSerialPushes;  // how often that was needed since the start
