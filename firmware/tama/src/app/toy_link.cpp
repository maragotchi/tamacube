#include "toy_link.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "link.h"

// The radio's record transport (link.cpp), as the other games' link code uses it.
extern "C" {
int linkxport_start(void);
void linkxport_send_many(const uint8_t *records, int count);
int linkxport_recv(uint8_t *record);
}

constexpr uint32_t RADIO_OFF_AFTER_MS = 20000;  // after the game last listened: time for another try after its FAIL
constexpr uint32_t RETRY_AFTER_MS = 2000;       // the radio did not start
constexpr uint64_t ASKED_LATELY = TG_CLOCK_HZ * 3 / 2;

static uint8_t family = 0;
static ConIr *ir = nullptr;
static ToyLinkJoin joining;
static bool ours = false;  // the radio is up for this link (not for another game's)
static bool listened = false;
static uint32_t listenedMs = 0, failedMs = 0, linkStartMs = 0, readsSeen = 0;
static uint32_t messagesOut = 0, messagesIn = 0, bytesOut = 0, bytesIn = 0, notHeard = 0, recordsOdd = 0;

ConIr *toyLinkAttach(uint8_t linkFamily) {
  family = linkFamily;
  ours = listened = false;
  failedMs = readsSeen = 0;
  joining = {};
  if (!ir)
    ir = (ConIr *)heap_caps_calloc(1, sizeof(ConIr), MALLOC_CAP_SPIRAM);
  if (ir)
    conir_reset(ir);
  return ir;
}

bool toyLinkUp() {
  return ours;
}

static void radioOff() {
  if (!ours)
    return;
  Serial.printf("[toy-link] radio off after %lu s: messages out %lu (%lu bytes) in %lu (%lu bytes)\n", (unsigned long)((millis() - linkStartMs) / 1000),
                (unsigned long)messagesOut, (unsigned long)bytesOut, (unsigned long)messagesIn, (unsigned long)bytesIn);
  ours = false;
  linkRadioStop();
  linkSetFamily(LINK_FAMILY_EPSON);
}

void toyLinkStop() {
  radioOff();
  listened = false;
}

// The radio on and off. `listens`: the game has listened for another toy since the last call.
static void radioStep(bool listens) {
  const uint32_t ms = millis();
  if (listens) {
    listened = true;
    listenedMs = ms;
  }
  if (ours && !linkRadioUp())
    ours = false;  // the radio layer stopped itself (its sends kept failing): started again below while it is wanted
  // (With the web app's USB link open the radio is not this link's to start.)
  const bool wanted = listened && ms - listenedMs < RADIO_OFF_AFTER_MS && (ours || linkMode() == LINK_ESPNOW);
  if (wanted && !ours && (!failedMs || ms - failedMs >= RETRY_AFTER_MS)) {
    linkSetFamily(family);
    if (linkxport_start()) {
      ours = true;
      failedMs = 0;
      linkStartMs = ms;
      messagesOut = messagesIn = bytesOut = bytesIn = notHeard = recordsOdd = 0;
      joining = {};
      Serial.printf("[toy-link] the game looks for another toy: radio up, internal heap %u free\n",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    } else {
      failedMs = ms | 1;
      linkSetFamily(LINK_FAMILY_EPSON);
      Serial.println("[toy-link] the radio did not start; trying again in 2 s");
    }
  }
  if (!wanted)
    toyLinkStop();
}

static void countOut(const uint8_t *record) {
  bytesOut += record[2] & 0x3F;
  messagesOut += (record[2] & TOYLINK_BEGIN) != 0;
}

bool toyLinkIrHold(uint64_t now) {
  return ours && ir && linkCounters().partners && conir_hold(ir, now, millis());
}

void toyLinkIrTick(uint64_t now) {
  if (!ir)
    return;
  conir_level(ir, now);
  const bool listens = ir->reads != readsSeen;
  readsSeen = ir->reads;
  radioStep(listens);
  if (!ours) {
    ir->out.r = ir->out.w;  // nobody to tell
    ir->asked = 0;
    return;
  }
  uint8_t record[TOYLINK_RECORD];
  while (toylink_from_ir(ir, family, record)) {
    countOut(record);
    linkxport_send_many(record, 1);
  }
  while (linkxport_recv(record)) {
    if (!toylink_to_ir(ir, family, record)) {
      recordsOdd++;
      continue;
    }
    bytesIn += record[2] & 0x3F;
    messagesIn += (record[2] & TOYLINK_BEGIN) != 0;
  }
  linkRadioTick();
}

void toyLinkPacketTick(TamaGo *core) {
  if (!core->link_on)
    tg_link_enable(core, 1);  // (a saved game, the test mode's end and a reset bring it back off)
  readsSeen = core->link_polls;
  radioStep(tg_link_polling(core, TG_CLOCK_HZ / 4));
  const bool friends = core->model == TG_MODEL_FRIENDS;
  uint8_t bytes[32];
  int n = 0;
  if (friends) {
    for (int b; n < (int)sizeof bytes && (b = tg_link_take_byte(core)) >= 0;)
      bytes[n++] = (uint8_t)b;
  } else if (tg_link_take(core, bytes)) {
    n = sizeof bytes;
  }
  if (!ours)
    return;
  if (n) {
    uint8_t records[TOYLINK_RECORD * 3];
    const int count = toylink_split(family, bytes, n, records);
    for (int i = 0; i < count; i++)
      countOut(records + i * TOYLINK_RECORD);
    linkxport_send_many(records, count);
  }
  uint8_t record[TOYLINK_RECORD];
  while (linkxport_recv(record)) {
    const int length = toylink_join(&joining, family, record);
    if (length < 0)
      recordsOdd++;
    if (length <= 0)
      continue;
    messagesIn++;
    bytesIn += (uint32_t)length;
    if (!tg_link_polling(core, ASKED_LATELY)) {
      notHeard++;  // as on the real toys: a toy that is not listening hears nothing, and the other one repeats
    } else if (friends) {
      for (int i = 0; i < length; i++)
        tg_link_give_byte(core, joining.bytes[i]);
    } else if (length == 32) {
      tg_link_give(core, joining.bytes);
    }
  }
  linkRadioTick();
}

void toyLinkReport() {
  const LinkCounters lc = linkCounters();
  Serial.printf("[toy-link] radio %s (family %02x, channel %u, other devices %u), the game listened %lu times, last %ld s ago; messages out %lu (%lu "
                "bytes) in %lu (%lu bytes), not listening %lu, not ours %lu\n",
                ours ? "up" : "off", family, lc.channel, lc.partners, (unsigned long)readsSeen, listenedMs ? (long)((millis() - listenedMs) / 1000) : -1L,
                (unsigned long)messagesOut, (unsigned long)bytesOut, (unsigned long)messagesIn, (unsigned long)bytesIn, (unsigned long)notHeard,
                (unsigned long)recordsOdd);
  Serial.flush();
  Serial.printf("[toy-link] stood still %lu times, messages cut short %lu; radio frames ok %lu failed %lu resent %lu, no device to send to %lu, beacons "
                "in %lu, send errors %lu; internal heap %u\n",
                (unsigned long)(ir ? ir->holds : 0), (unsigned long)(ir ? ir->dry : 0), (unsigned long)lc.framesOk, (unsigned long)lc.framesFailed,
                (unsigned long)lc.framesResent, (unsigned long)lc.unsent, (unsigned long)lc.beaconsIn, (unsigned long)lc.sendErrors,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
