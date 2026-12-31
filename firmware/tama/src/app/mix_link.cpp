#include "mix_link.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "app.h"
#include "core_exports.h"
#include "link.h"

// The radio's record transport (link.cpp), as the other games' link code uses it.
extern "C" {
int linkxport_start(void);
void linkxport_send(const uint8_t *record);
int linkxport_recv(uint8_t *record);
}

// The Meets / On link's record (meets/meets_irpipe.h): {mark, n, n bytes, padding}. The same here, so the two kinds of game talk.
constexpr int RECORD_SIZE = 16, RECORD_BYTES = 14;
constexpr uint8_t RECORD_MARK = 0x4D;
constexpr uint32_t PORT_ON_BEFORE_RADIO_MS = 100;  // shorter uses of the port are not a link
constexpr uint32_t RADIO_OFF_AFTER_MS = 3000;      // after the game let go of the port
constexpr uint32_t RETRY_AFTER_MS = 2000;          // the radio did not start
// The game answers a search within 62 ms, and a byte may be about 25 ms under way each way (PC test of two games, 2026-12-28), so
// the bytes cannot wait for the next pass of the loop (up to 8 ms of game, then the picture): they are looked after once this much
// of the game's time has gone by (half a millisecond at its 30 MHz; a tick is 34 microseconds, or up to 3.9 ms while the game sleeps),
// and while the loop waits for the picture to go out.
constexpr uint32_t CYCLES_PER_SERVICE = 15000;

static uint8_t out[RECORD_BYTES], outN = 0;         // what the game sent since the last record
static uint8_t in[RECORD_BYTES], inN = 0, inAt = 0;  // the record being handed to the game
static uint32_t portOnSinceMs = 0, portLastOnMs = 0, failedMs = 0, linkStartMs = 0;
static uint64_t servicedAtCycles = 0;
static bool portOn = false, ours = false;  // ours: the radio is up for this link (not for another game's)
static uint32_t bytesOut = 0, bytesIn = 0, recordsOut = 0, recordsIn = 0, recordsOdd = 0, lateRecords = 0, bytesUnsent = 0;

static void flushOut() {
  if (!outN)
    return;
  uint8_t record[RECORD_SIZE] = {RECORD_MARK, outN};
  memcpy(record + 2, out, outN);
  outN = 0;
  recordsOut++;
  linkxport_send(record);
}

// From the core, while the game runs: a byte it sends.
static void onByte(Emu *, uint8_t b) {
  if (!ours) {  // nobody to tell; the game's stack repeats its search
    bytesUnsent++;
    return;
  }
  bytesOut++;
  out[outN++] = b;
  if (outN == RECORD_BYTES)
    flushOut();
}

// What arrived goes to the game's port, as far as its queue takes it; the rest stays in the radio's queue.
static void feed() {
  for (;;) {
    while (inAt < inN && mix_ir_room() > 0)
      bytesIn += (uint32_t)mix_ir_receive(&in[inAt++], 1);
    if (inAt < inN)
      return;
    uint8_t record[RECORD_SIZE];
    if (!linkxport_recv(record))
      return;
    inN = inAt = 0;
    if (record[0] != RECORD_MARK || record[1] > RECORD_BYTES) {  // not this kind of link's (another kind of game nearby)
      recordsOdd++;
      continue;
    }
    inN = record[1];
    memcpy(in, record + 2, inN);
    recordsIn++;
  }
}

static void serviceOnce() {
  flushOut();
  feed();
  linkRadioTick();  // beacons, the other device, frames waiting to go
}

void mixLinkAttach() {
  mix_ir_attach(onByte);
  mix_ir_quick(1);  // the other toy's bytes go to the game as fast as it takes them (core/inc/l27.h)
  outN = inN = inAt = 0;
  ours = false;
  portOn = false;
}

bool mixLinkHasRadio() {
  return ours;
}

void mixLinkAfterTick() {
  if (!ours || !portOn || E->cycles - servicedAtCycles < CYCLES_PER_SERVICE)
    return;
  servicedAtCycles = E->cycles;
  serviceOnce();
}

void mixLinkWhileWaiting() {
  if (ours && portOn)
    serviceOnce();
}

static void radioOff(uint32_t ms) {
  Serial.printf("[mix-link] radio off after %lu s: the game sent %lu bytes and took %lu, records out %lu in %lu (not ours %lu)\n",
                (unsigned long)((ms - linkStartMs) / 1000), (unsigned long)bytesOut, (unsigned long)bytesIn,
                (unsigned long)recordsOut, (unsigned long)recordsIn, (unsigned long)recordsOdd);
  uint32_t pictures, pixels, waits;  // what the core did natively for the link since the start (core/inc/mixlink.h)
  mix_link_stats(&pictures, &pixels, &waits);
  Serial.printf("[mix-link] done natively so far: %lu pictures (%lu pixels) straight to the panel, %lu waits\n", (unsigned long)pictures,
                (unsigned long)pixels, (unsigned long)waits);
  ours = false;
  linkRadioStop();
  linkSetFamily(LINK_FAMILY_EPSON);
}

void mixLinkTick(uint32_t ms) {
  if (!E->l27.on)
    return;
  const bool on = mix_ir_on(E) != 0;
  if (on && !portOn) {
    portOnSinceMs = ms;
    mix_ir_drop();  // nothing of an earlier link is left for this one
  }
  if (!on && portOn && ours)  // how long the game had its port on: the waiting and connecting screens
    Serial.printf("[mix-link] the game's port is off again after %lu ms\n", (unsigned long)(ms - portOnSinceMs));
  portOn = on;
  if (on)
    portLastOnMs = ms;

  if (ours && !linkRadioUp())
    ours = false;  // the radio layer stopped itself (its sends kept failing): started again below while the port is on
  if (on && !ours && ms - portOnSinceMs >= PORT_ON_BEFORE_RADIO_MS && (!failedMs || ms - failedMs >= RETRY_AFTER_MS)) {
    linkSetFamily(LINK_FAMILY_MEETS);  // devices running an m!x, a Meets, an On or a Some pair up with this one
    if (linkxport_start()) {
      ours = true;
      failedMs = 0;
      linkStartMs = ms;
      bytesOut = bytesIn = recordsOut = recordsIn = recordsOdd = lateRecords = bytesUnsent = 0;
      outN = inN = inAt = 0;
      Serial.printf("[mix-link] the game's infrared port is on: radio up, internal heap %u free\n",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    } else {
      failedMs = ms | 1;
      Serial.println("[mix-link] the radio did not start; trying again in 2 s");
    }
  }
  if (!ours)
    return;
  if (on) {
    serviceOnce();
  } else {  // the game let go of the port: what still arrives is not kept for the next link
    flushOut();
    uint8_t record[RECORD_SIZE];
    while (linkxport_recv(record))
      lateRecords++;
    inN = inAt = 0;
    linkRadioTick();
  }
  if (!on && ms - portLastOnMs >= RADIO_OFF_AFTER_MS)
    radioOff(ms);
}

void mixLinkReport() {
  if (!E->l27.on)
    return;
  const LinkCounters lc = linkCounters();
  Serial.flush();
  Serial.printf("[mix-link] port %s, radio %s (channel %u, other devices %u), game bytes out %lu in %lu (sent with no radio %lu); "
                "records out %lu in %lu (not ours %lu, after the link %lu, dropped %lu)\n",
                mix_ir_on(E) ? "on" : "off", ours ? "up" : "off", lc.channel, lc.partners, (unsigned long)bytesOut,
                (unsigned long)bytesIn, (unsigned long)bytesUnsent, (unsigned long)recordsOut, (unsigned long)recordsIn,
                (unsigned long)recordsOdd, (unsigned long)lateRecords, (unsigned long)lc.recordsDropped);
  Serial.flush();
  Serial.printf("[mix-link] frames ok %lu failed %lu resent %lu, queued %lu, no device to send to %lu, beacons in %lu, send errors %lu; "
                "internal heap %u\n",
                (unsigned long)lc.framesOk, (unsigned long)lc.framesFailed, (unsigned long)lc.framesResent, (unsigned long)lc.queued,
                (unsigned long)lc.unsent, (unsigned long)lc.beaconsIn, (unsigned long)lc.sendErrors,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
