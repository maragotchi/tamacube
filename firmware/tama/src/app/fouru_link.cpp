#include "fouru_link.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "../core/fourulink.h"
#include "app.h"
#include "core_exports.h"
#include "link.h"

// The radio's record transport (link.cpp), as the other games' link code uses it.
extern "C" {
int linkxport_start(void);
void linkxport_send_many(const uint8_t *records, int count);
int linkxport_recv(uint8_t *record);
int linkxport_avail(void);
}

constexpr uint32_t RETRY_AFTER_MS = 2000;     // the radio did not start
constexpr uint32_t BUSY_MS = 2000;            // after a frame: the radio is looked after between the game's ticks
constexpr uint32_t CYCLES_PER_SERVICE = 15000;  // half a millisecond of the game's time at its 30 MHz

static FouruGate gate;
static FouruJoin joining;
static bool ours = false;  // the radio is up for this link (not for another game's)
static uint32_t failedMs = 0, linkStartMs = 0, lastFrameMs = 0;
static bool frameSeen = false, menuWasOpen = false;
static uint64_t servicedAtCycles = 0;
static uint32_t framesOut = 0, framesIn = 0, bytesOut = 0, bytesIn = 0, framesUnsent = 0, recordsOdd = 0;

static void noteFrame(bool heard) {
  lastFrameMs = millis();
  frameSeen = true;
  if (heard)
    fouru_gate_heard(&gate, lastFrameMs);  // two toys are at it: the radio stays for their second round (core/fourulink.h)
  else
    fouru_gate_traffic(&gate, lastFrameMs);
}

// From the chip model, while the game runs: a frame for the other toy.
static void airTx(const uint8_t *frame, int len) {
  noteFrame(false);  // the searching toy's first call turns the radio on, if its menu has not (fouruLinkTick)
  if (!ours) {
    framesUnsent++;
    return;
  }
  uint8_t records[16 * 6];
  const int count = fouru_frame_records(frame, len, records);
  if (!count)
    return;
  framesOut++;
  bytesOut += (uint32_t)len;
  linkxport_send_many(records, count);  // one radio frame
}

// From the chip model, every tick of the chip: a whole frame of the other toy, if one is here.
static int airRx(uint8_t *out, int max) {
  if (!ours || !linkxport_avail())
    return 0;
  uint8_t record[16];
  while (linkxport_recv(record)) {
    const int len = fouru_frame_join(&joining, record);
    if (len < 0)
      recordsOdd++;
    if (len <= 0)
      continue;
    noteFrame(true);
    framesIn++;
    bytesIn += (uint32_t)len;
    const int n = len < max ? len : max;
    memcpy(out, joining.frame, (size_t)n);
    return n;
  }
  return 0;
}

void fouruLinkAttach() {
  pn512_air_tx = airTx;
  pn512_air_rx = airRx;
  gate = {};
  joining = {};
  ours = false;
  frameSeen = menuWasOpen = false;
  failedMs = 0;
}

bool fouruLinkHasRadio() {
  return ours;
}

static bool busy(uint32_t ms) {
  return ours && frameSeen && ms - lastFrameMs < BUSY_MS;
}

void fouruLinkAfterTick() {
  if (!ours || !frameSeen || E->cycles - servicedAtCycles < CYCLES_PER_SERVICE)
    return;
  servicedAtCycles = E->cycles;
  if (busy(millis()))
    linkRadioTick();  // the frame under way gets its acknowledgement, the next one leaves
}

void fouruLinkWhileWaiting() {
  if (busy(millis()))
    linkRadioTick();
}

static void radioOff(uint32_t ms) {
  Serial.printf("[4u-link] radio off after %lu s: frames out %lu (%lu bytes) in %lu (%lu bytes), sent with no radio %lu, records not ours %lu\n",
                (unsigned long)((ms - linkStartMs) / 1000), (unsigned long)framesOut, (unsigned long)bytesOut, (unsigned long)framesIn,
                (unsigned long)bytesIn, (unsigned long)framesUnsent, (unsigned long)recordsOdd);
  ours = false;
  linkRadioStop();
  linkSetFamily(LINK_FAMILY_EPSON);
}

void fouruLinkTick(uint32_t ms) {
  if (!E->dev.nfc_pn512)
    return;
  const bool menuOpen = fouru_menu_open(E) != 0;
  if (menuOpen)
    fouru_gate_menu(&gate, ms);
  if (menuOpen != menuWasOpen) {
    menuWasOpen = menuOpen;
    Serial.printf("[4u-link] the game's connection menu is %s\n", menuOpen ? "open" : "closed");
  }
  // (With the web app's USB link open the radio is not this link's to start: its records would go down the cable.)
  const bool wanted = fouru_gate_wanted(&gate, ms) != 0 && (ours || linkMode() == LINK_ESPNOW);

  if (ours && !linkRadioUp())
    ours = false;  // the radio layer stopped itself (its sends kept failing): started again below while it is wanted
  if (wanted && !ours && (!failedMs || ms - failedMs >= RETRY_AFTER_MS)) {
    linkSetFamily(LINK_FAMILY_NFC);  // devices running a 4U or a 4U+ pair up with this one
    if (linkxport_start()) {
      ours = true;
      failedMs = 0;
      linkStartMs = ms;
      framesOut = framesIn = bytesOut = bytesIn = framesUnsent = recordsOdd = 0;
      joining = {};
      Serial.printf("[4u-link] radio up (%s), internal heap %u free\n", menuOpen ? "the connection menu is open" : "the game calls another toy",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    } else {
      failedMs = ms | 1;
      Serial.println("[4u-link] the radio did not start; trying again in 2 s");
    }
  }
  if (ours && !wanted)
    radioOff(ms);
}

void fouruLinkReport() {
  if (!E->dev.nfc_pn512)
    return;
  const LinkCounters lc = linkCounters();
  const uint32_t ms = millis();
  Serial.flush();
  Serial.printf("[4u-link] connection menu %s (last open %ld s ago), radio %s (channel %u, other devices %u), frames out %lu (%lu bytes) in %lu "
                "(%lu bytes), sent with no radio %lu, records not ours %lu\n",
                fouru_menu_open(E) ? "open" : "closed", gate.menu_seen ? (long)((ms - gate.menu_ms) / 1000) : -1L, ours ? "up" : "off",
                lc.channel, lc.partners, (unsigned long)framesOut, (unsigned long)bytesOut, (unsigned long)framesIn, (unsigned long)bytesIn,
                (unsigned long)framesUnsent, (unsigned long)recordsOdd);
  Serial.flush();
  Serial.printf("[4u-link] chip: frames sent %llu heard %llu dropped %llu; radio frames ok %lu failed %lu resent %lu, queued %lu, no device to send to "
                "%lu, beacons in %lu, send errors %lu; internal heap %u\n",
                (unsigned long long)E->nfc.rf_sent, (unsigned long long)E->nfc.rf_rcvd, (unsigned long long)E->nfc.rf_dropped,
                (unsigned long)lc.framesOk, (unsigned long)lc.framesFailed, (unsigned long)lc.framesResent, (unsigned long)lc.queued,
                (unsigned long)lc.unsent, (unsigned long)lc.beaconsIn, (unsigned long)lc.sendErrors,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
