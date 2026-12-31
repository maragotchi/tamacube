// Board-to-board link. Handhelds exchange IR pulses (the emulated IR port makes 16-byte time-stamped records,
// core/link_esp.c); this module carries those records between the boards over ESP-NOW, or over USB serial to a PC bridge.
// Two boards, or up to four for a P's with two or three friends: every board hears every other one (link_peers.h).
//
// How the boards find each other: every board broadcasts a 4-byte beacon {7A 71 channel fixed} every 50 ms; once it
// hears another board's beacon it adds it as a unicast peer, so ESP-NOW acknowledges and retries every frame.
// Records go out in frames {A7, seq, up to 14 records}, one frame in flight at a time, to each of the other boards; a frame
// that was delivered but whose acknowledgement got lost is recognised by its sequence number on the receiving side.
//
// The radio is only on while a game is on its Link screen (or has just finished a link): it starts when the game first
// touches the IR code and stops 45 s after the last exchange, which saves battery.
#pragma once
#include <Arduino.h>

void linkRadioTick();  // from the main loop: beacons, peer handling, sending queued frames
void linkRadioStop();  // radio off now (or the USB link closed)
bool linkRadioUp();

// Records waiting to leave or to be read by the game.
bool linkTrafficPending();

// A record that arrived over the USB bridge (serial frame A5 5A + 16 bytes).
void linkAcceptBridgeRecord(const uint8_t *record);

enum LinkMode : uint8_t { LINK_USB_BRIDGE = 1, LINK_ESPNOW = 2 };
// Boards only pair with boards whose beacon carries the same family byte: the handhelds with infrared pulses or bytes (Plus Color to
// P's) are one family, the Meets / On / Some, whose records hold another thing (meets/meets_irpipe.h), another, and the 4U and 4U+,
// whose records hold the frames of their NFC chip (core/fourulink.h), a third. The Connection v3, the Uratama, the Tama-Go and the Friends
// (tamago/toylink.h) link with their own kind only: one family each.
constexpr uint8_t LINK_FAMILY_EPSON = 0x71, LINK_FAMILY_MEETS = 0x72, LINK_FAMILY_NFC = 0x73, LINK_FAMILY_V3 = 0x74, LINK_FAMILY_URATAMA = 0x75,
                  LINK_FAMILY_TAMAGO = 0x76, LINK_FAMILY_FRIENDS = 0x77, LINK_FAMILY_LAST = LINK_FAMILY_FRIENDS;
void linkSetFamily(uint8_t family);  // before the radio starts
void linkSetMode(LinkMode mode);
// The board runs on its battery, so the web app is gone, whether it said so or not. Left in the USB mode the board would never sleep, as its link
// counts as open, and could not link with another board until a restart.
void linkCableOut();
LinkMode linkMode();

struct LinkCounters {
  uint32_t recordsOut, recordsIn, recordsDropped;
  uint32_t framesOk, framesFailed, framesResent;
  uint32_t queued, lost, beaconsIn, sendErrors;
  int lastSendError;
  uint8_t channel;
  bool up;
  uint8_t partners;  // other boards the radio sends to
  uint32_t unsent;   // records dropped for want of a partner (a family that never broadcasts)
};
LinkCounters linkCounters();

