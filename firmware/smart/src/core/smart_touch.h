/* The Smart's touch screen as the app and the core pass it on: the zones, the button and what the app knows of the finger. */
#ifndef SMART_TOUCH_H
#define SMART_TOUCH_H
/* bit 0 the bottom right zone, 1 top right, 2 top left, 3 bottom left, 4 the button */
#define SM_TOUCH_NEW 0x20u    /* sm_touch_play() only: a touch starts with this zone. Left out when the game sees the zone already; after a step without touch when it sees another */
#define SM_TOUCH_TAP 0x40u    /* no swipe will come of this touch: it is a tap, or a finger lying still */
#define SM_TOUCH_MORE 0x80u   /* sm_touch_play() only: another stroke of a finger that has swiped already. Left out where the game looks for swipes but not for rubs or circles */
#define SM_TOUCH_HOLD 0x100u  /* sm_input() only: held on purpose, too long for a tap */
#endif
