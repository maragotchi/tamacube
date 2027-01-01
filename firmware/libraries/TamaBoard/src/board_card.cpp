#include "board_card.h"

#include <SD.h>
#include <sd_diskio.h>

#include "board_pins.h"

static uint32_t cardHz = 20000000;
static bool answered = false;

// The reset command by hand, outside the card library: an empty slot does not answer it. Only for a card that is not mounted.
static bool cardThere(SPIClass &spi) {
  static const uint8_t RESET[6] = {0x40, 0, 0, 0, 0, 0x95};
  spi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);
  spi.beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  for (int i = 0; i < 20; i++)
    spi.transfer(0xFF);  // the clocks a card wants after it gets power
  uint8_t answer = 0xFF;
  for (int attempt = 0; attempt < 2 && answer != 0x01; attempt++) {
    digitalWrite(SD_CS, LOW);
    for (uint8_t b : RESET)
      spi.transfer(b);
    answer = 0xFF;
    for (int i = 0; i < 9 && (answer & 0x80); i++)
      answer = spi.transfer(0xFF);
    digitalWrite(SD_CS, HIGH);
    spi.transfer(0xFF);
  }
  spi.endTransaction();
  spi.end();
  return answer == 0x01;
}

static bool startAt(SPIClass &spi, uint32_t hz) {
  spi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  if (SD.begin(SD_CS, spi, hz))
    return true;
  SD.end();
  spi.end();
  return false;
}

bool boardCardStart(SPIClass &spi, bool again) {
  answered = true;
  if (startAt(spi, cardHz))
    return true;
  const int failedAt = sdStartFail;
  answered = cardThere(spi);
  if (again || !answered)
    return false;
  delay(100);
  if (startAt(spi, cardHz)) {
    Serial.printf("[card] started at the second try (the first gave up at step %d)\n", failedAt);
    return true;
  }
  sdStartTolerant = true;
  for (uint32_t hz : {20000000u, 10000000u, 4000000u, 1000000u}) {
    if (!startAt(spi, hz))
      continue;
    cardHz = hz;
    Serial.printf("[card] started at %u MHz with the tolerant start (the plain one gave up at step %d)\n", (unsigned)(hz / 1000000), failedAt);
    return true;
  }
  Serial.printf("[card] a card answers, but it cannot be read: plain start step %d, tolerant step %d\n", failedAt, sdStartFail);
  sdStartTolerant = false;
  return false;
}

bool boardCardAnswers() {
  return answered;
}
