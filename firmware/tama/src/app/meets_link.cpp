#include "../flavor.h"
#if TAMA_HAS_MEETS /* the whole file: see flavor.h */
#include "meets_link.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "../meets/meets_core.h"
#include "../meets/meets_irpipe.h"
#include "link.h"

// The radio's record transport (link.cpp), as the other games' link code uses it.
extern "C" {
int linkxport_start(void);
void linkxport_send(const uint8_t *record);
int linkxport_recv(uint8_t *record);
}

// The game's stack waits 66 ms for an answer to its search and a few hundred for most others. A device that is busy drawing answers
// late and the radio adds its own few milliseconds, so the stack's clock runs slower here. Four times slower stood 80 ms of delay each
// way where the toy's own clock stood 20 (PC test with two games, 2026-12-27); twice slower stands 40 ms and 120 ms hiccups in the
// device model and is 3.3 s quicker on two devices (CONNECTING 27.6 s -> 24.3 s, no frame failed or resent), so it is 2.
constexpr uint8_t STACK_CLOCK_DIVIDER = 2;
// The port takes 24 bytes a tick, twice the toy's 115,200 baud: the radio carries far more, and with the stack's buffer helpers done
// natively (meets/meets_core.c native_ir) the game's sending handler fits that in a tick. More gains nothing: the device cannot
// interpret the handler any faster (PC model of the device's loop, 2026-12-27: 36 a tick was no quicker than 24).
constexpr uint8_t LINE_BYTES_PER_TICK = 24;
constexpr uint32_t PORT_ON_BEFORE_RADIO_MS = 100;  // the port is on for 5 ms at every start of the game: not a link
constexpr uint32_t RADIO_OFF_AFTER_MS = 3000;      // after the game let go of the port
constexpr uint32_t RETRY_AFTER_MS = 2000;          // the radio did not start

static MeetsIrPipe irPipe;
static uint32_t portOnSinceMs = 0, portLastOnMs = 0, failedMs = 0, linkStartMs = 0;
static bool portOn = false, ours = false;  // ours: the radio is up for this link (not for another game's)
static uint32_t txAtStart = 0, rxAtStart = 0, lateRecords = 0;

static void pipeSend(void *, const uint8_t *record) {
  linkxport_send(record);
}
static int pipeRecv(void *, uint8_t *record) {
  return linkxport_recv(record);
}

// From the core, inside a tick: a byte the game sends.
static void onIrByte(MeetsCore *, void *, uint8_t b) {
  if (ours)
    meets_irpipe_put(&irPipe, b);  // nobody to tell otherwise; the game's stack repeats its search
}

void meetsLinkAttach(MeetsCore *core) {
  irPipe = MeetsIrPipe{};
  irPipe.send = pipeSend;
  irPipe.recv = pipeRecv;
  core->on_ir_tx = onIrByte;
  core->ir_clock_div = STACK_CLOCK_DIVIDER;
  core->ir_per_tick = LINE_BYTES_PER_TICK;
  ours = false;
  portOn = false;
}

static void radioOff(MeetsCore *core, uint32_t ms) {
  Serial.printf("[meets-link] radio off after %lu s: the game sent %lu bytes and took %lu, records out %lu in %lu (not ours %lu)\n",
                (unsigned long)((ms - linkStartMs) / 1000), (unsigned long)(core->ir_tx_n - txAtStart),
                (unsigned long)(core->ir_rx_n - rxAtStart), (unsigned long)irPipe.records_out, (unsigned long)irPipe.records_in,
                (unsigned long)irPipe.records_odd);
  ours = false;
  linkRadioStop();
  linkSetFamily(LINK_FAMILY_EPSON);
}

// The pipe and the radio looked after once, with the port on: what the game sent goes out, what arrived goes to the game.
static void serviceOnce(MeetsCore *core) {
  meets_irpipe_flush(&irPipe);        // what the game sent since the last time
  meets_irpipe_feed(&irPipe, core);  // what arrived, as far as the core takes it
  linkRadioTick();                  // beacons, the other device, frames waiting to go
}

// The same after every tick of a link and while a picture goes to the panel (app/meets.cpp). Once a pass of the loop was too
// seldom: a pass is up to 8 ms of ticks and the picture's 6 ms came on top 30 times a second, so each of a link's 480 answers sat
// about 9 ms before the radio got it and 7 ms before the other game did (measured on two devices, 2026-12-27: a play date's
// CONNECTING 24.4 s once a pass, 21.7 s with the pictures too, 19.6 s after every tick; no frame failed).
void meetsLinkService(MeetsCore *core) {
  if (ours && portOn)
    serviceOnce(core);
}

void meetsLinkTick(MeetsCore *core, uint32_t ms) {
  const bool on = meets_ir_on(core) && !core->powered_off;
  if (on && !portOn) {
    portOnSinceMs = ms;
    core->ir_rx_r = core->ir_rx_w;  // nothing of an earlier link is left for this one
  }
  if (!on && portOn && ours)  // how long the game had its port on: the time its CONNECTING screen took
    Serial.printf("[meets-link] the game's port is off again after %lu ms\n", (unsigned long)(ms - portOnSinceMs));
  portOn = on;
  if (on)
    portLastOnMs = ms;

  if (ours && !linkRadioUp())
    ours = false;  // the radio layer stopped itself (its sends kept failing): started again below while the port is on
  if (on && !ours && ms - portOnSinceMs >= PORT_ON_BEFORE_RADIO_MS && (!failedMs || ms - failedMs >= RETRY_AFTER_MS)) {
    linkSetFamily(LINK_FAMILY_MEETS);  // only devices running a Meets / On / Some pair up with this one
    if (linkxport_start()) {
      ours = true;
      failedMs = 0;
      linkStartMs = ms;
      txAtStart = core->ir_tx_n;
      rxAtStart = core->ir_rx_n;
      irPipe.records_out = irPipe.records_in = irPipe.records_odd = 0;
      lateRecords = 0;
      meets_irpipe_reset(&irPipe);
      Serial.printf("[meets-link] the game's infrared port is on: radio up, internal heap %u free\n",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    } else {
      failedMs = ms | 1;
      Serial.println("[meets-link] the radio did not start; trying again in 2 s");
    }
  }
  if (!ours)
    return;
  if (on) {
    serviceOnce(core);
  } else {  // the game let go of the port: what still arrives is not kept for the next link
    meets_irpipe_flush(&irPipe);
    uint8_t record[MEETS_IRPIPE_RECORD];
    while (linkxport_recv(record))
      lateRecords++;
    meets_irpipe_reset(&irPipe);
    linkRadioTick();
  }
  if (!on && ms - portLastOnMs >= RADIO_OFF_AFTER_MS)
    radioOff(core, ms);
}

void meetsLinkReport(MeetsCore *core) {
  const LinkCounters lc = linkCounters();
  Serial.printf("[meets-link] port %s, radio %s (channel %u, other devices %u), game bytes out %lu in %lu, waiting in the core %u; "
                "records out %lu (no device to send to: %lu) in %lu (not ours %lu, after the link %lu, dropped %lu); frames ok %lu "
                "failed %lu resent %lu, queued %lu\n",
                meets_ir_on(core) ? "on" : "off", ours ? "up" : "off", lc.channel, lc.partners, (unsigned long)core->ir_tx_n,
                (unsigned long)core->ir_rx_n, (unsigned)(uint16_t)(core->ir_rx_w - core->ir_rx_r), (unsigned long)irPipe.records_out,
                (unsigned long)lc.unsent, (unsigned long)irPipe.records_in, (unsigned long)irPipe.records_odd, (unsigned long)lateRecords,
                (unsigned long)lc.recordsDropped,
                (unsigned long)lc.framesOk, (unsigned long)lc.framesFailed, (unsigned long)lc.framesResent, (unsigned long)lc.queued);
  // (a second line, sent once the first has gone: the USB port takes about 280 characters at a time and drops the rest)
  Serial.flush();
  Serial.printf("[meets-link] beacons in %lu, send errors %lu; stack clock 1/%u, %u bytes a tick; native: buffer helpers %lu + %lu "
                "(found %d), pixels %lu (found %d); internal heap %u\n",
                (unsigned long)lc.beaconsIn, (unsigned long)lc.sendErrors, (unsigned)core->ir_clock_div,
                (unsigned)core->ir_per_tick, (unsigned long)core->ir_nat_calls[0], (unsigned long)core->ir_nat_calls[1],
                core->fw && core->fw->ir_len && core->fw->ir_byte, (unsigned long)core->pt_calls, core->fw && core->fw->comp != 0,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
#endif /* TAMA_HAS_MEETS */
