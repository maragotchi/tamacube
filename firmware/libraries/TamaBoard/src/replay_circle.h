// A circle drawn backwards (anti-clockwise) on the touch screen, for the Replay mod. Nothing of the board in here: the PC tests run this file.
#pragma once
#include <math.h>
#include <stdint.h>

// One stroke, from the finger's touch to its lift. The path is followed in steps of STEP pixels or more, so a trembling finger does not
// count. What makes it a circle: it has turned left nearly all the way round, it is about as wide as high, it is back near where it began, and
// it has a circle's room inside. So stroking to and fro, a tap, a long press and a circle the other way round are none.
class ReplayCircle {
 public:
  void lift() { down = false; }
  bool drawing() const { return moved; }  // the finger is, or was the last time it was there, going somewhere: no tap and no long press
  // The beginning of the circle, by the look of it: it goes round to the left, and across as well as up or down.
  bool curving() const { return down && (done || (turned < -CURVE && right - left >= MOVED && bottom - top >= MOVED)); }
  uint32_t startedMs() const { return startMs; }

  // Where the finger is now. True once, when the circle is complete: the finger may still be there.
  bool at(int x, int y, uint32_t ms) {
    if (!down) {
      down = true;
      moved = done = false;
      startMs = ms;
      startX = lastX = left = right = x;
      startY = lastY = top = bottom = y;
      stepX = stepY = 0;
      turned = twiceArea = 0;
      return false;
    }
    const int dx = x - lastX, dy = y - lastY;
    if (done || dx * dx + dy * dy < STEP * STEP)
      return false;
    if (stepX || stepY)
      turned += atan2f((float)(stepX * dy - stepY * dx), (float)(stepX * dx + stepY * dy));  // > 0: to the right (y goes down)
    twiceArea += (float)((lastX - startX) * (y - startY) - (x - startX) * (lastY - startY));
    stepX = dx;
    stepY = dy;
    lastX = x;
    lastY = y;
    if (x < left) left = x;
    if (x > right) right = x;
    if (y < top) top = y;
    if (y > bottom) bottom = y;
    const int w = right - left, h = bottom - top, longer = w > h ? w : h, shorter = w > h ? h : w;
    if (longer >= MOVED)
      moved = true;
    const int backX = x - startX, backY = y - startY;
    done = turned <= -ROUND && turned >= -TWICE_ROUND && shorter >= SMALLEST && longer * 10 <= shorter * 22 &&
           (backX * backX + backY * backY) * 4 <= longer * longer && -twiceArea >= (float)w * (float)h && ms - startMs <= SLOWEST_MS;
    return done;
  }

 private:
  static constexpr int STEP = 14, MOVED = 40, SMALLEST = 80;  // of the panel's 480 pixels
  static constexpr float ROUND = 5.0f, TWICE_ROUND = 12.0f, CURVE = 0.9f;   // radians: 290 degrees, the finger's last bit is not waited for
  static constexpr uint32_t SLOWEST_MS = 4000;
  bool down = false, moved = false, done = false;
  uint32_t startMs = 0;
  int startX = 0, startY = 0, lastX = 0, lastY = 0, stepX = 0, stepY = 0, left = 0, right = 0, top = 0, bottom = 0;
  float turned = 0, twiceArea = 0;
};
