#include "link.h"

#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include "app.h"
#include "core_exports.h"

// The table of the other boards is used by the Wi-Fi task (receive and sent callbacks) and by the main task.
static portMUX_TYPE peersLock = portMUX_INITIALIZER_UNLOCKED;
#define LINK_PEERS_LOCK() portENTER_CRITICAL(&peersLock)
#define LINK_PEERS_UNLOCK() portEXIT_CRITICAL(&peersLock)
#include "link_peers.h"

constexpr int RX_QUEUE = 1024;  // records, in PSRAM
constexpr int TX_QUEUE = 1024;
constexpr int RECORD_SIZE = LINK_RECORD_SIZE;
constexpr uint8_t BEACON_0 = 0x7A;
constexpr uint8_t LINK_FRAME_MEETS = 0xA8;  // {A8, seq, records...}: the Meets / On family's frames (link.h)
constexpr uint8_t LINK_FRAME_NFC = 0xA9;    // the 4U family's
// (from here on a family's frames start with a byte of their own in the order of the families: AA the v3 ... AD the Friends)
constexpr uint8_t LINK_FRAME_LAST = LINK_FRAME_RECORDS + (LINK_FAMILY_LAST - LINK_FAMILY_EPSON);
static_assert(LINK_FRAME_NFC - LINK_FRAME_RECORDS == LINK_FAMILY_NFC - LINK_FAMILY_EPSON, "frame bytes follow the families");
static uint8_t beaconFamily = LINK_FAMILY_EPSON;  // the beacon's second byte (link.h)
constexpr uint32_t BEACON_INTERVAL_MS = 50;
constexpr uint32_t REPORT_INTERVAL_MS = 5000;
constexpr uint8_t FIRST_CHANNEL = 1, LAST_CHANNEL = 13;

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static LinkMode mode = LINK_ESPNOW;
static bool radioUp = false;   // the link is up, over the radio or over USB
static bool espNowUp = false;  // Wi-Fi and ESP-NOW are on
static bool radioRestartDue = false;  // sends kept failing: linkRadioTick turns the radio off, outside the game's turn
static uint8_t channel = FIRST_CHANNEL;
static void wifiDown();

// ---- receive side: records from the other board, read by the game --------------------------------------------------------
static uint8_t (*rxRing)[RECORD_SIZE];
static volatile uint32_t rxWrite = 0, rxRead = 0, rxDropped = 0;
static portMUX_TYPE rxLock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t recordsIn = 0, recordsOut = 0;

static void pushReceived(const uint8_t *record) {
  portENTER_CRITICAL(&rxLock);
  if (rxRing && rxWrite - rxRead < RX_QUEUE) {
    memcpy(rxRing[rxWrite % RX_QUEUE], record, RECORD_SIZE);
    rxWrite++;
  } else {
    rxDropped++;
  }
  portEXIT_CRITICAL(&rxLock);
  recordsIn++;
}

void linkAcceptBridgeRecord(const uint8_t *record) {
  pushReceived(record);
}

// ---- the other boards: up to three, see link_peers.h --------------------------------------------------------------------------
static LinkPeers peers;
static volatile uint8_t beaconChannel = 0, beaconFixed = 0;
static uint32_t beaconSentMs = 0, reportMs = 0;
static volatile uint32_t beaconsIn = 0;

// ---- send side: a queue of records, sent as frames with one frame in flight ---------------------------------------------
static uint8_t (*txRing)[RECORD_SIZE];
static uint32_t txDropped = 0;

static void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  const uint8_t *from = info ? info->src_addr : nullptr;
  if (len == 4 && data[0] == BEACON_0 && data[1] >= LINK_FAMILY_EPSON && data[1] <= LINK_FAMILY_LAST) {
    if (data[1] != beaconFamily)
      return;  // a board with another family of game on its Link screen: not a partner
    beaconChannel = data[2];
    beaconFixed = data[3];
    beaconsIn++;
    // A board that cannot move and is on another channel is followed first (followBeacon); its next beacon makes it a partner.
    if (from && (!data[3] || data[2] == channel))
      linkPeersHeard(peers, from, millis());
    return;
  }
  if (len >= 2 && (len - 2) % RECORD_SIZE == 0 && data[0] >= LINK_FRAME_RECORDS && data[0] <= LINK_FRAME_LAST) {
    if (data[0] != (peers.frameKind ? peers.frameKind : LINK_FRAME_RECORDS))
      return;  // another family's frame
    if (!from || !linkPeersTakeFrame(peers, from, data[1], millis()))
      return;  // a repeat (the frame arrived but its acknowledgement was lost), or a fourth other board
    for (int o = 2; o + RECORD_SIZE <= len; o += RECORD_SIZE)
      pushReceived(data + o);
    return;
  }
  if (len % RECORD_SIZE)
    return;  // nothing of ours
  for (int o = 0; o + RECORD_SIZE <= len; o += RECORD_SIZE)
    pushReceived(data + o);  // plain records (USB bridge tests)
}

static void onSent(const esp_now_send_info_t *tx, esp_now_send_status_t status) {
  if (!tx || !tx->des_addr || tx->des_addr[0] == 0xFF)
    return;  // beacons and broadcasts have no acknowledgement
  linkPeersSent(peers, tx->des_addr, status == ESP_NOW_SEND_SUCCESS);
}

// ---- what link_peers.h needs of the radio --------------------------------------------------------------------------------------
static int radioSend(void *, const uint8_t *mac, const uint8_t *data, int len) {
  return (int)esp_now_send(mac ? mac : BROADCAST, data, len);
}

static bool radioAddPeer(void *, const uint8_t *mac) {
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;
  peer.encrypt = false;
  const bool added = esp_now_add_peer(&peer) == ESP_OK || esp_now_is_peer_exist(mac);
  static uint32_t failureSaidMs = 0;
  if (added || millis() - failureSaidMs > 2000) {  // a failed add is tried again with every tick: say it now and then only
    if (!added)
      failureSaidMs = millis();
    Serial.printf("[link] other board %02x:%02x:%02x:%02x:%02x:%02x on channel %u%s\n", mac[0], mac[1], mac[2], mac[3], mac[4],
                  mac[5], channel, added ? "" : " (add failed)");
  }
  return added;
}

static void radioDelPeer(void *, const uint8_t *mac) {
  esp_now_del_peer(mac);
  Serial.printf("[link] board %02x:%02x:%02x:%02x:%02x:%02x quiet or not acking - searching for it again\n", mac[0], mac[1], mac[2],
                mac[3], mac[4], mac[5]);
}

// A group of three or four boards: 6 Mbit/s for the frames to each board, in place of the 1 Mbit/s that ESP-NOW uses by default.
// The boards lie next to each other, so the shorter reach does not matter.
static void radioSetFast(void *, const uint8_t *mac) {
  esp_now_rate_config_t rate = {};
  rate.phymode = WIFI_PHY_MODE_11G;
  rate.rate = WIFI_PHY_RATE_6M;
  const esp_err_t err = esp_now_set_peer_rate_config(mac, &rate);
  Serial.printf("[link] board %02x:%02x:%02x:%02x:%02x:%02x: quicker rate for a group %s (0x%x)\n", mac[0], mac[1], mac[2], mac[3],
                mac[4], mac[5], err == ESP_OK ? "set" : "NOT set", (unsigned)err);
}

static const LinkRadioOps radioOps = {nullptr, radioSend, radioAddPeer, radioDelPeer, radioSetFast};

// Moves the send queue along; called often from the main task.
static void pumpSendQueue() {
  linkPeersPump(peers, radioOps, millis());
  if (peers.restartDue) {
    peers.restartDue = false;
    Serial.printf("[link] send keeps failing (err 0x%x, internal heap free %u): restarting the radio\n",
                  (unsigned)peers.lastSendError, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    radioRestartDue = true;  // not here: this can be inside the core's link_tx, which goes on using E->link
  }
}

static void sendBeacon() {
  const uint8_t beacon[4] = {BEACON_0, beaconFamily, channel, 0};
  esp_now_send(BROADCAST, beacon, sizeof beacon);
}

static void followBeacon() {
  const uint8_t heard = beaconChannel;
  if (!heard)
    return;
  beaconChannel = 0;
  if (beaconFixed && heard != channel && heard >= FIRST_CHANNEL && heard <= LAST_CHANNEL) {
    channel = heard;  // the other board cannot move: go to its channel
    esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
    Serial.printf("[link] moved to the other board's channel %u\n", channel);
  }
}

static void reportHealth(uint32_t ms) {
  const int boards = linkPeersCount(peers, false);
  if (!boards || ms - reportMs < REPORT_INTERVAL_MS)
    return;
  reportMs = ms;
  Serial.printf(
      "[link] ch %u  other boards %d  records out %lu in %lu (dropped %lu)  frames ok %lu failed %lu resent %lu  queued %lu lost %lu  "
      "beacons in %lu  ir tx %lu rx %lu  send errors %lu (last 0x%x)  heap %u\n",
      channel, boards, (unsigned long)recordsOut, (unsigned long)recordsIn, (unsigned long)rxDropped,
      (unsigned long)peers.sendOk, (unsigned long)peers.sendFail, (unsigned long)peers.framesResent,
      (unsigned long)(peers.txWrite - peers.txRead), (unsigned long)txDropped, (unsigned long)beaconsIn,
      (unsigned long)E->irg_tx_events, (unsigned long)E->irg_rx_events, (unsigned long)peers.sendErrors,
      (unsigned)peers.lastSendError, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void linkRadioTick() {
  if (!radioUp || mode != LINK_ESPNOW)
    return;
  if (radioRestartDue) {
    radioRestartDue = false;
    linkRadioStop();  // the game's link code starts it again when it next uses the IR port
    return;
  }
  pumpSendQueue();
  const uint32_t ms = millis();
  if (ms - beaconSentMs >= BEACON_INTERVAL_MS) {
    beaconSentMs = ms;
    sendBeacon();
  }
  followBeacon();
  linkPeersAddNew(peers, radioOps);
  linkPeersDropGone(peers, radioOps, ms);
  reportHealth(ms);
}

void linkRadioStop() {
  if (!radioUp)
    return;
  Serial.println(espNowUp ? "[link] radio off (not on the Link screen)" : "[link] USB link closed");
  if (espNowUp) {
    esp_now_unregister_recv_cb();
    esp_now_unregister_send_cb();
    esp_now_deinit();
    wifiDown();
    espNowUp = false;
  }
  radioUp = false;
  beaconChannel = 0;
  linkPeersReset(peers);  // the radio forgot its partners with esp_now_deinit
  rxRead = rxWrite;
  link_close(&E->auto_link_storage);
  E->link = NULL;
}

bool linkRadioUp() {
  return radioUp;
}
bool linkTrafficPending() {
  return peers.txWrite != peers.txRead || rxRead != rxWrite;
}
// From the radio to USB or back: the link closes, and the game's link code opens it again, the new way, when it next uses the IR port. (It used to
// go on as if nothing had changed: back on the radio it found no other board, and over USB the Wi-Fi stayed on for nothing.)
void linkSetMode(LinkMode m) {
  if (m == mode)
    return;
  linkRadioStop();
  mode = m;
}
void linkCableOut() {
  if (mode != LINK_USB_BRIDGE)
    return;
  linkSetMode(LINK_ESPNOW);
  Serial.println("[link] mode ESP-NOW: the cable is out");
}
LinkMode linkMode() {
  return mode;
}
void linkSetFamily(uint8_t family) {
  beaconFamily = family;
  peers.frameKind = family == LINK_FAMILY_EPSON ? 0 : (uint8_t)(LINK_FRAME_RECORDS + (family - LINK_FAMILY_EPSON));
  peers.partnersOnly = family != LINK_FAMILY_EPSON;
}

LinkCounters linkCounters() {
  return {recordsOut, recordsIn, rxDropped, peers.sendOk, peers.sendFail, peers.framesResent, peers.txWrite - peers.txRead,
          txDropped, beaconsIn, peers.sendErrors, peers.lastSendError, channel, radioUp, (uint8_t)linkPeersCount(peers, true),
          peers.unsent};
}

// ---- Wi-Fi on and off, by hand -------------------------------------------------------------------------------------------------
// ESP-NOW needs the Wi-Fi driver running and nothing else. The Arduino WiFi class also starts the network stack, its own event task
// and two network interfaces: about 19 KB of internal RAM that never came back after the first link, on top of the 25 KB a running
// radio took, which left a P's 8 to 14 KB with the radio on (2026-12-27: one board had 7.8 KB, every send was refused with
// ESP_ERR_ESPNOW_NO_MEM and it sat on STANDBY). Here: the default event loop (the driver posts to it), the driver, station mode.
static bool wifiOn = false;
static bool wifiUp() {
  if (wifiOn)
    return true;
  const esp_err_t loop = esp_event_loop_create_default();
  if (loop != ESP_OK && loop != ESP_ERR_INVALID_STATE) {  // INVALID_STATE: it is there already
    Serial.printf("[link] event loop not made (0x%x)\n", (unsigned)loop);
    return false;
  }
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  cfg.static_tx_buf_num = 0;  // as the Arduino core sets them with PSRAM: sending from dynamic buffers
  cfg.dynamic_tx_buf_num = 32;
  cfg.tx_buf_type = 1;
  cfg.cache_tx_buf_num = 4;
  cfg.static_rx_buf_num = 4;
  cfg.dynamic_rx_buf_num = 32;
  cfg.nvs_enable = 0;  // nothing of ours is kept by the driver
  esp_err_t err = esp_wifi_init(&cfg);
  if (err == ESP_OK)
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (err == ESP_OK)
    err = esp_wifi_set_mode(WIFI_MODE_STA);
  if (err == ESP_OK)
    err = esp_wifi_start();
  if (err != ESP_OK) {
    Serial.printf("[link] Wi-Fi not started (0x%x)\n", (unsigned)err);
    esp_wifi_deinit();
    return false;
  }
  esp_wifi_set_ps(WIFI_PS_NONE);  // the radio listens all the time while a link is on
  wifiOn = true;
  return true;
}

static void wifiDown() {
  if (!wifiOn)
    return;
  esp_wifi_stop();
  esp_wifi_deinit();
  wifiOn = false;
}

// ---- the core's transport interface (core/link_esp.c) ------------------------------------------------------------------------

extern "C" int linkxport_start(void) {
  if (radioUp)
    return 1;
  if (!rxRing)
    rxRing = (uint8_t (*)[RECORD_SIZE])heap_caps_calloc(RX_QUEUE, RECORD_SIZE, MALLOC_CAP_SPIRAM);
  if (!txRing)
    txRing = (uint8_t (*)[RECORD_SIZE])heap_caps_calloc(TX_QUEUE, RECORD_SIZE, MALLOC_CAP_SPIRAM);
  peers.ring = txRing;
  peers.ringSize = TX_QUEUE;
  if (mode == LINK_ESPNOW) {
    const unsigned freeBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   largestBefore = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const bool started = wifiUp();
    wifi_mode_t wifiMode = WIFI_MODE_NULL;
    esp_wifi_get_mode(&wifiMode);
    Serial.printf("[link] Wi-Fi %s (mode %d), internal heap %u free / %u largest before, %u after\n",
                  started ? "started" : "FAILED to start", (int)wifiMode, freeBefore, largestBefore,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (!started)
      return 0;
    esp_wifi_set_channel(FIRST_CHANNEL, WIFI_SECOND_CHAN_NONE);
    channel = FIRST_CHANNEL;
    if (esp_now_init() != ESP_OK) {
      Serial.println("[link] ESP-NOW init failed");
      wifiDown();
      return 0;
    }
    espNowUp = true;
    esp_now_register_recv_cb(onReceive);
    esp_now_register_send_cb(onSent);
    esp_now_peer_info_t broadcast = {};
    memcpy(broadcast.peer_addr, BROADCAST, 6);
    broadcast.channel = 0;  // 0 = the current channel
    broadcast.encrypt = false;
    esp_now_add_peer(&broadcast);
    Serial.printf("[link] ESP-NOW up (searching from channel %u)\n", channel);
  } else {
    Serial.println("[link] USB serial bridge mode");
  }
  radioUp = true;
  return 1;
}

extern "C" void linkxport_send(const uint8_t *record) {
  recordsOut++;
  if (mode == LINK_ESPNOW) {
    if (!txRing)
      return;
    if (!linkPeersQueue(peers, record)) {  // the others have been gone for long: do not grow without bound
      txDropped++;
      return;
    }
    pumpSendQueue();
  } else {
    uint8_t frame[2 + RECORD_SIZE] = {0xA5, 0x5A};
    memcpy(frame + 2, record, RECORD_SIZE);
    Serial.write(frame, sizeof frame);
  }
}

// Several records that belong together (a frame of the 4U's NFC chip, fouru_link.cpp): they leave in one radio frame.
extern "C" void linkxport_send_many(const uint8_t *records, int count) {
  if (mode != LINK_ESPNOW) {
    for (int i = 0; i < count; i++)
      linkxport_send(records + i * RECORD_SIZE);
    return;
  }
  recordsOut += (uint32_t)count;
  if (!txRing)
    return;
  for (int i = 0; i < count; i++)
    if (!linkPeersQueue(peers, records + i * RECORD_SIZE))
      txDropped++;
  pumpSendQueue();
}

extern "C" int linkxport_avail(void) {
  return rxRead != rxWrite;
}

extern "C" int linkxport_recv(uint8_t *record) {
  int got = 0;
  portENTER_CRITICAL(&rxLock);
  if (rxRead != rxWrite) {
    memcpy(record, rxRing[rxRead % RX_QUEUE], RECORD_SIZE);
    rxRead++;
    got = 1;
  }
  portEXIT_CRITICAL(&rxLock);
  return got;
}
