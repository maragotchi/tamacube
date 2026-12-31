#include "board_rest.h"
#ifndef TAMA_BOARD_LCD154
#include <esp_attr.h>
#include <hal/dma_types.h>
#include <hal/gdma_ll.h>
#include <hal/spi_ll.h>
#include <soc/gdma_channel.h>
#include <soc/gdma_struct.h>
#include <soc/spi_struct.h>

uint32_t boardRestClocks = 160;  // 40 were enough on the owner's board

namespace {
constexpr int WORDS = SOC_SPI_SCT_BUFFER_NUM_MAX, USER = SPI_LL_USER_REG_POS + SPI_LL_CONF_BUFFER_OFFSET, LENGTH = SPI_LL_MS_DLEN_REG_POS + SPI_LL_CONF_BUFFER_OFFSET;
enum { START = 1, LAST = 2 };                       // which of the settings a line needs
DRAM_ATTR uint32_t settings[2][4][WORDS];           // for each chain: the unit's registers before a line
DRAM_ATTR dma_descriptor_t links[2][2 * BOARD_REST_LINES];  // settings, line, settings, line, ...

dma_descriptor_t *link(dma_descriptor_t *d, const void *from, size_t bytes, bool last) {
  d->dw0.size = d->dw0.length = bytes;
  d->dw0.err_eof = 0;
  d->dw0.suc_eof = 1;
  d->dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
  d->buffer = (void *)from;
  d->next = last ? nullptr : d + 1;
  return d + 1;
}
}  // namespace

// The driver has set up its transfer (the first line) and is about to start it.
void IRAM_ATTR boardRestBefore(spi_transaction_t *t) {
  BoardRest *rest = (BoardRest *)t->user;
  if (!rest)
    return;
  int channel = 0;  // the one that feeds the SPI unit
  while (channel < SOC_GDMA_PAIRS_PER_GROUP_MAX && GDMA.channel[channel].out.peri_sel.sel != SOC_GDMA_TRIG_PERIPH_SPI2)
    channel++;
  if (channel == SOC_GDMA_PAIRS_PER_GROUP_MAX)
    return;
  uint32_t(*set)[WORDS] = settings[rest->which];
  spi_ll_init_conf_buffer(&GPSPI2, set[0]);
  set[0][LENGTH] = (uint32_t)rest->dots * 16 - 1;
  for (int i = 3; i >= 0; i--) {
    if (i)
      memcpy(set[i], set[0], sizeof set[0]);
    uint32_t user = set[0][USER] & ~(SPI_USR_COMMAND_M | SPI_USR_ADDR_M | SPI_USR_CONF_NXT_M);
    if (i & START)
      user |= SPI_USR_COMMAND_M | SPI_USR_ADDR_M;
    if (!(i & LAST))
      user |= SPI_USR_CONF_NXT_M;
    set[i][USER] = user;
  }
  dma_descriptor_t *const chain = links[rest->which], *d = chain;
  const uint16_t *from = rest->from;
  for (int l = 0; l < rest->lines; l++, from += rest->dots) {
    const bool last = l == rest->lines - 1;
    d = link(d, set[(rest->first && !l ? START : 0) | (last ? LAST : 0)], sizeof set[0], false);
    d = link(d, from, (size_t)rest->dots * 2, last);
  }
  gdma_ll_tx_stop(&GDMA, channel);
  gdma_ll_tx_reset_channel(&GDMA, channel);
  spi_ll_dma_tx_fifo_reset(&GPSPI2);
  spi_ll_outfifo_empty_clr(&GPSPI2);
  gdma_ll_tx_set_desc_addr(&GDMA, channel, (uint32_t)chain);
  gdma_ll_tx_start(&GDMA, channel);
  spi_ll_set_magic_number(&GPSPI2, SPI_LL_SCT_MAGIC_NUMBER);
  spi_ll_set_conf_phase_bits_len(&GPSPI2, boardRestClocks);
  spi_ll_clear_intr(&GPSPI2, SPI_LL_INTR_SEG_DONE);
  spi_ll_conf_state_enable(&GPSPI2, true);
  rest->on = true;
}

void IRAM_ATTR boardRestWait(BoardRest &rest) {
  if (!rest.on)
    return;
  while (!spi_ll_get_intr(&GPSPI2, SPI_LL_INTR_SEG_DONE))
    ;
  rest.on = false;
  spi_ll_conf_state_enable(&GPSPI2, false);
  spi_ll_clear_intr(&GPSPI2, SPI_LL_INTR_SEG_DONE);
  spi_ll_set_int_stat(&GPSPI2);  // what the driver looks for
}
#endif
