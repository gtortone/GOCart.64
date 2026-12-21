/*
 * SPI slave on the EXT header, see ext_spi.h
 *
 * One transaction (CS low) is one frame: the DMA receives the request while it
 * sends the response prepared before. The SPI is reset before every frame, so
 * that a wrong transaction (short, long, started while core0 was busy) has no
 * effect on the next one. No interrupts: the end of a frame is polled.
 */
#ifdef EXT_SPI

#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"

#include "board.h"
#include "ext_link.h"
#include "ext_spi.h"

// the clock comes from the master: only a valid value for spi_init()
#define EXT_SPI_BAUDRATE      1000000

// max time to move the last bytes from the SPI FIFO to the memory
#define EXT_SPI_DRAIN_US      10

static uint8_t rx_frame[EXT_REQUEST_SIZE];
static uint8_t tx_frame[EXT_RESPONSE_SIZE];

static uint rx_dma, tx_dma;
static bool armed;         // ready for a transaction

static inline bool cs_high(void) {
   return gpio_get(EXT_SPI_CS);
}

// bytes received since the SPI has been armed
static uint32_t rx_count(void) {
   return EXT_REQUEST_SIZE - dma_channel_hw_addr(rx_dma)->transfer_count;
}

static void arm(void) {

   dma_channel_cleanup(rx_dma);
   dma_channel_cleanup(tx_dma);

   ext_link_response(tx_frame);

   // reset: both FIFOs empty
   spi_init(EXT_SPI_PORT, EXT_SPI_BAUDRATE);
   spi_set_format(EXT_SPI_PORT, 8, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);
   spi_set_slave(EXT_SPI_PORT, true);

   dma_channel_config c = dma_channel_get_default_config(rx_dma);
   channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
   channel_config_set_dreq(&c, spi_get_dreq(EXT_SPI_PORT, false));
   channel_config_set_read_increment(&c, false);
   channel_config_set_write_increment(&c, true);
   dma_channel_configure(rx_dma, &c, rx_frame, &spi_get_hw(EXT_SPI_PORT)->dr,
                         EXT_REQUEST_SIZE, true);

   c = dma_channel_get_default_config(tx_dma);
   channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
   channel_config_set_dreq(&c, spi_get_dreq(EXT_SPI_PORT, true));
   channel_config_set_read_increment(&c, true);
   channel_config_set_write_increment(&c, false);
   dma_channel_configure(tx_dma, &c, &spi_get_hw(EXT_SPI_PORT)->dr, tx_frame,
                         EXT_RESPONSE_SIZE, true);

   armed = true;
}

void ext_spi_init(void) {

   // the pull-ups keep the idle levels when nothing is connected
   gpio_set_function(EXT_SPI_RX, GPIO_FUNC_SPI);
   gpio_set_function(EXT_SPI_CS, GPIO_FUNC_SPI);
   gpio_set_function(EXT_SPI_SCK, GPIO_FUNC_SPI);
   gpio_set_function(EXT_SPI_TX, GPIO_FUNC_SPI);
   gpio_pull_up(EXT_SPI_RX);
   gpio_pull_up(EXT_SPI_CS);
   gpio_pull_up(EXT_SPI_SCK);

   rx_dma = dma_claim_unused_channel(true);
   tx_dma = dma_claim_unused_channel(true);
   armed = false;
}

// true if a transaction has ended: a frame is in rx_frame if complete is true
static bool transaction_ended(bool *complete) {

   // the order matters: bytes received and then CS high = transaction ended
   if (rx_count() == 0 || !cs_high())
      return false;

   uint32_t t0 = time_us_32();
   while (rx_count() < EXT_REQUEST_SIZE && time_us_32() - t0 < EXT_SPI_DRAIN_US)
      tight_loop_contents();

   // bytes left in the FIFO: the transaction was too long
   *complete = rx_count() == EXT_REQUEST_SIZE && !spi_is_readable(EXT_SPI_PORT);
   return true;
}

bool ext_spi_poll(void) {

   bool complete;
   if (armed && transaction_ended(&complete)) {
      armed = false;
      if (complete)
         ext_link_request(rx_frame);
   }

   // ready for the next request before the slow operations: the DMA receives it
   // while the blocks are written on the SD card. While CS is low the SPI would
   // start in the middle of a frame
   if (!armed) {
      if (!cs_high())
         return false;
      arm();
   }

   EXT_EVENT event = ext_link_poll();

   // new response: prepared again, if the master is not reading the old one
   // (it gets the new one after this transaction)
   if (event != EXT_NONE && rx_count() == 0 && cs_high())
      arm();

   return event == EXT_STARTED;
}

#endif
