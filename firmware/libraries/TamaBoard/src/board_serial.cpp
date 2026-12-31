#include "board_serial.h"

#include <hal/usb_serial_jtag_ll.h>

constexpr uint32_t PATIENCE_MS = 5000;
constexpr size_t PIECE = 64;  // one USB packet
constexpr uint32_t STUCK_MS = 5;  // the computer fetches a packet every millisecond or so

uint32_t boardSerialPushes = 0;

void boardSerialTick() {
  static int emptyRoom = 0;          // the room in an empty buffer: the most ever seen
  static uint32_t waitingSince = 0;  // 0: nothing waits
  const int room = Serial.isPlugged() ? Serial.availableForWrite() : emptyRoom;
  emptyRoom = max(emptyRoom, room);
  if (room == emptyRoom || !usb_serial_jtag_ll_txfifo_writable()) {  // all sent, no cable, or the computer has yet to fetch the last packet
    waitingSince = 0;
    return;
  }
  const uint32_t ms = millis() | 1;
  if (!waitingSince)
    waitingSince = ms;
  if (ms - waitingSince < STUCK_MS)
    return;
  waitingSince = 0;
  // An empty packet. When the computer has fetched it, the chip reports its buffer empty once more, and the driver goes on from there. (Its interrupt runs
  // on this core, so it cannot come in between while the report is switched on.)
  portDISABLE_INTERRUPTS();
  usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
  portENABLE_INTERRUPTS();
  usb_serial_jtag_ll_txfifo_flush();
  boardSerialPushes++;
}

bool boardSerialSend(const uint8_t *data, size_t n) {
  while (n) {
    const size_t piece = min(n, PIECE);
    for (const uint32_t t0 = millis(); (size_t)Serial.availableForWrite() < piece; delay(1)) {
      boardSerialTick();
      if (millis() - t0 > PATIENCE_MS)
        return false;
    }
    Serial.write(data, piece);
    data += piece;
    n -= piece;
  }
  return true;
}
