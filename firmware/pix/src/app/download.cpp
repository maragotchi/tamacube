#include "download.h"

#include <TamaBoard.h>

#include "core.h"
#include "download_items.h"
#include "menu.h"
#include "qrcode3.h"
#include "sound.h"

// The reader task's context pointer, by ROM (tools/pix/README.md "Download codes").
static uint32_t readerPointerAt() {
  switch (pix_rom()) {
    case PIX_ROM_PARTY:
      return 0x30000740u;
    case PIX_ROM_V3:
      return 0x3000063Cu;
    default:
      return 0;
  }
}

bool downloadReaderOn() {
  const uint32_t at = readerPointerAt();
  uint8_t word[4] = {0, 0, 0, 0};
  if (!at || !pix_power() || arm_read(at, word, 4) != 0)
    return false;
  return (word[0] | word[1] | word[2] | word[3]) != 0;
}

// ---- the list ----------------------------------------------------------------------------------------------------------------------------
static int groupShown = 0;
static void groupText(int row, char *name, size_t nameSize, char *state, size_t stateSize) {
  strlcpy(name, DOWNLOAD_GROUPS[row].name, nameSize);
  snprintf(state, stateSize, "%d", (int)DOWNLOAD_GROUPS[row].count);
}
static void itemText(int row, char *name, size_t nameSize, char *, size_t) {
  strlcpy(name, DOWNLOAD_ITEMS[DOWNLOAD_GROUPS[groupShown].first + row].name, nameSize);
}

// The groups, then a group's items. The item chosen, or nullptr (C held at the groups).
static const DownloadItem *runList() {
  static int lastItem[DOWNLOAD_GROUP_COUNT];
  const DownloadItem *chosen = nullptr;
  if (!menuListsOpen())
    return nullptr;
  while (!chosen) {
    const int group = menuList("Download", DOWNLOAD_GROUP_COUNT, groupShown, groupText);
    if (group < 0)
      break;
    groupShown = group;
    const int item = menuList(DOWNLOAD_GROUPS[group].name, DOWNLOAD_GROUPS[group].count, lastItem[group], itemText);
    if (item >= 0) {
      lastItem[group] = item;
      chosen = &DOWNLOAD_ITEMS[DOWNLOAD_GROUPS[group].first + item];
    }
  }
  menuListsClose();
  return chosen;
}

// ---- when the list opens, and what follows it ------------------------------------------------------------------------------------
constexpr uint32_t GIVEN_MS = 12000;  // the toy takes a given item at its reader's next look, well within a second; if not by now, the list again
constexpr uint32_t C_PRESS_MS = 300, C_AGAIN_MS = 2500;
constexpr uint32_t LIST_AFTER_MS = 600;
static bool wasOn = false;         // the reader was up at the last look
static bool handled = false;       // the list was shown for this visit to the screen
static uint32_t givenMs = 0;       // an item was handed to the core then (0: none)
static uint32_t cDownUntilMs = 0, cAgainMs = 0;
static int cPresses = 0;

bool downloadPressC() {
  return cDownUntilMs && (int32_t)(millis() - cDownUntilMs) < 0;
}

bool downloadPoll() {
  const uint32_t now = millis();
  if (!downloadReaderOn()) {
    wasOn = false;
    handled = false;
    givenMs = 0;
    cDownUntilMs = cAgainMs = 0;
    cPresses = 0;
    return false;
  }
  if (cAgainMs && (int32_t)(now - cAgainMs) >= 0 && cPresses < 3) {  // the toy is still in the screen: its C again
    cDownUntilMs = now + C_PRESS_MS;
    cAgainMs = now + C_AGAIN_MS;
    cPresses++;
  }
  if (givenMs && now - givenMs > GIVEN_MS) {
    Serial.printf("[pix] download: the toy has not taken the item (%s); the list again\n", pix_qr_waiting() ? "still waiting" : "taken, the screen stayed");
    givenMs = 0;
    handled = false;
  }
  // The reader comes up half a second after DOWNLOAD is chosen, just as the toy's confirm jingle ends; the list stops the toy, and the
  // jingle's last note with it. So the list waits a little.
  static uint32_t readerSinceMs = 0;
  if (!wasOn)
    readerSinceMs = now ? now : 1;
  wasOn = true;
  if (handled || now - readerSinceMs < LIST_AFTER_MS)
    return false;
  handled = true;
  soundSetSupply(SOUND_SUPPLY_NONE);  // the toy is paused: a sound cut short now is not the toy's speed
  Serial.println("[pix] download list open");
  const DownloadItem *item = runList();
  if (item) {
    uint8_t payload[qr3::PAYLOAD_BYTES];
    qr3::downloadPayload(item->group, item->number, payload);
    const int why = pix_qr_give(payload, qr3::PAYLOAD_BYTES);
    givenMs = millis();
    if (!givenMs)
      givenMs = 1;
    Serial.printf("[pix] download: %s (group %d, number %d)%s\n", item->name, item->group, item->number, why ? ": the core refused it" : "");
  } else {
    Serial.println("[pix] download list left: the toy's C");
    cDownUntilMs = millis() + C_PRESS_MS;
    cAgainMs = millis() + C_AGAIN_MS;
    cPresses = 1;
  }
  return true;
}
