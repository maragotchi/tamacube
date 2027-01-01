// Quick taps on A, B and C, one after another (Speed: Fast menus). The toy takes a press only if it sees the button go down after having
// seen it up, and it looks at its own pace, not at all while a screen fades: taps in quick succession ran together or were missed. Here every
// press waits its turn, is held until the toy has taken it (pix_tap_taken), and is let go until the toy has seen that too.
#pragma once

// Before each frame of the toy: `mask` is what it would see at its own speed. That is given back as it is while `usable` is false (a slide,
// all three buttons, the camera, the toy switched off), and presses that waited are dropped. A new screen drops them too, all but one: more
// would act on a screen that was not there yet when they were made.
unsigned tapsStep(unsigned mask, bool usable);
int tapsHow();  // how soon the press being played is a tap: PIX_TAPS_* of the core
