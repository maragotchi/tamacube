#include "taps.h"

#include <string.h>

#include "core.h"
#include "input.h"

constexpr int WAITING_MAX = 3;       // more than this and the toy would run on after the last tap: about half a second
constexpr int TAP_FRAMES = 8;        // for a scene that looks at the buttons themselves and has no use for a tap
constexpr int FORGOT_FRAMES = 30;    // (a press held longer than half a second is none for the toy either: 37 frames)
constexpr int UNSEEN_MAX_FRAMES = 60, UP_MAX_FRAMES = 12;  // a toy that does not look at all (it loads, or fades): this long at most

static uint8_t queue[WAITING_MAX];
static int waiting = 0;
static int button = -1;  // the one being played (0 A, 1 B, 2 C)
static bool up = false, taken = false;
static bool looked = false, again = false;  // the toy had begun with this press; it is pressed a second time
static int frames = 0;

// Let go (the same button again says so too), and with another press waiting, this one cannot become a slide or all three buttons. Key C held down opens the menu: it is a tap when it is let go, or opening the
// menu would also go back in the toy.
int tapsHow() {
  return waiting && (queue[0] == button || !(inputDown() & (1u << button))) ? PIX_TAPS_NOW : button == 2 && inputKeys().c ? PIX_TAPS_SLIDING : PIX_TAPS_QUICK;
}

unsigned tapsStep(unsigned mask, bool usable) {
  static uint8_t known[3];
  const bool opening = pix_scene_over();
  if (opening) {
    const int most = button >= 0 && !up && !taken ? 0 : 1;
    waiting = min(waiting, most);
  }
  for (int i = 0; i < 3; i++) {
    const uint8_t presses = inputPresses(i);
    for (; known[i] != presses; known[i]++)
      if (usable && waiting < (opening ? 1 : WAITING_MAX))
        queue[waiting++] = (uint8_t)i;
      else if (usable && queue[waiting - 1] != i)
        queue[waiting - 1] = (uint8_t)i;  // no room: a choice counts more than one more step on the way to it
  }
  if (!usable) {
    waiting = 0;
    button = -1;
    return mask;
  }
  if (button >= 0) {
    frames++;
    if (up) {
      if (pix_tap_ready(button) || frames >= UP_MAX_FRAMES) {
        if (again) {
          up = again = taken = looked = false;
          frames = 0;
          pix_tap_taken(button);
        } else {
          button = -1;
        }
      }
    } else {
      taken = pix_tap_taken(button) || taken;
      const int pending = pix_tap_pending(button);
      // A screen that opens forgets the presses the toy had begun with: once more, then.
      const bool forgot = looked && !taken && !pending && frames < FORGOT_FRAMES;
      looked = looked || pending == 2;
      const bool held = !waiting && (inputDown() & (1u << button));  // kept down as long as the finger is, unless another press waits
      if (forgot || (!held && (taken || frames >= (pending ? UNSEEN_MAX_FRAMES : TAP_FRAMES)))) {
        up = true;
        again = forgot;
        if (forgot)
          waiting = 0;
        frames = 0;
      }
    }
  }
  if (button < 0 && waiting) {
    button = queue[0];
    waiting--;
    memmove(queue, queue + 1, waiting);
    up = taken = looked = again = false;
    frames = 0;
    pix_tap_taken(button);  // (one from before)
  }
  return button >= 0 && !up ? 1u << button : 0;
}
