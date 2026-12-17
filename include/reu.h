#ifndef REU_H
#define REU_H

/*
 * REU emulation: hardware side (see reu_engine.h for the registers)
 *
 * The REU memory is in the PSRAM (1 MB), or in crt_buf if there is no PSRAM
 * (256K, like a Commodore 1764). The REU is available with programs (PRG,
 * D64/T64 entries) and BASIC, not with cartridge images, that use the same
 * memory and, many of them, the same I/O area ($DF00-$DFFF).
 *
 * An access to the PSRAM takes ~150 ns (300 ns with the check), a C64 cycle
 * ~1 us: the transfers run at full speed, the PIO FIFOs cover the accesses
 * delayed by the flash reads of core0 (same QSPI bus).
 *
 * The IRQ line follows the interrupt pending bit of $DF00.
 */

#include <stdint.h>
#include "hardware/pio.h"
#include "hardware/pio_instructions.h"
#include "hardware/structs/io_bank0.h"
#include "reu_engine.h"
#include "board.h"
#include "c64_interface.h"
#include "cartridge.h"
#include "reu_bus.pio.h"

#define REU_PSRAM_SIZE  (1024 * 1024)
#define REU_SRAM_SIZE   (256 * 1024)
#define REU_SRAM        (crt_buf + CRT_BUFFER_SIZE - REU_SRAM_SIZE)

/*
 * Read cycles: time from the PHI2 rising edge to the sample of the data bus.
 * The 6510 reads the bus when PHI2 falls (~500 ns) and needs the data 100 ns
 * before. Too short: the data of slow chips is not ready; too long: the bus
 * is sampled when it is released already. See the shell command "reu sample".
 */
#ifndef REU_SAMPLE_NS
#define REU_SAMPLE_NS   430
#endif
#define REU_SAMPLE_MIN  200
#define REU_SAMPLE_MAX  480

/*
 * 1: the cycle after a write is done also if BA has just gone low, like in
 * the REC (effects synchronized to the raster may depend on it)
 * 0: no transfer with BA low. Shell command "reu bawrite"
 */
#ifndef REU_BA_WRITE
#define REU_BA_WRITE    1
#endif

extern ReuState reu;

// programs are started with the REU (default), "reu=" in the configuration
// file. The options menu of a program has the opposite choice
extern bool reu_enabled;

// bytes of the REU on this board (after psram_init)
uint32_t reu_size(void);

// load the PIO program (core0, at boot)
void reu_init(void);

// core0, core1 stopped: REU in the power-on state, memory cleared, A0-A15 and
// R/W given to the PIO
void reu_start(void);

// core0, core1 stopped: pins back to the SIO (no effect if not started)
void reu_stop(void);

/*
 * core1: D0-D7
 *
 * While the REU is on the pins belong to the PIO, for the transfers and for
 * the register reads: changing their function takes ~0.2 us, too long in a
 * bus cycle and before a transfer, that starts in the cycle after the
 * command. The SIO can still read them.
 */
#define REU_PIO            pio1        // pio0: dma_bus.pio
#define REU_SM             0           // transfers
#define REU_SM_REG         1           // register reads: never enabled, it
                                       // executes the instructions written here

// before the first register access (~0.2 us)
void reu_pins_to_pio(void);

// drive the data bus with a register value
static REU_INLINE void reu_drive(uint8_t data) {
   REU_PIO->txf[REU_SM_REG] = data;
   (void)REU_PIO->fstat;               // the byte is in the FIFO
   REU_PIO->sm[REU_SM_REG].instr = pio_encode_pull(false, true);
   REU_PIO->sm[REU_SM_REG].instr = pio_encode_mov(pio_pins, pio_osr);
   REU_PIO->sm[REU_SM_REG].instr = PIO_MOV_PINDIRS_NOT_NULL;
}

static REU_INLINE void reu_undrive(void) {
   REU_PIO->sm[REU_SM_REG].instr = PIO_MOV_PINDIRS_NULL;
}

// FIFO words of a cycle, without address and data (the program is at offset 0):
// bit n is the GPIO of A0 + n
#define REU_WORD_READ      ((1u << (RW - PINROMADDR)) | ((uint32_t)reu_bus_offset_do_read << 17))
#define REU_WORD_WRITE     ((uint32_t)reu_bus_offset_do_write << 17)
#define REU_WORD_IDLE      (0x1FFFFu | ((uint32_t)reu_bus_offset_do_idle << 17))

/*
 * Bus cycles of reu_transfer() (core1, code in RAM)
 */
struct ReuPioBus {

   // cycles that can still be driven if BA is low (Y, see reu_bus.pio)
   static inline uint32_t ba_cycles;

   // the FIFO was found empty since the last done(): the next cycle will be
   // seen as soon as it ends
   static inline bool waiting;
   // the last cycle was seen as soon as it ended
   static inline bool on_time;

   static inline bool ba_write;        // see REU_BA_WRITE

   static REU_INLINE void begin(void) {
      c64_dma_assert();
      waiting = false;
      REU_PIO->sm[REU_SM].instr = pio_encode_set(pio_y, ba_cycles);
      // normally PHI2 is low here; if it is high already (late), from the top:
      // the cycle is lost
      REU_PIO->sm[REU_SM].instr = (sio_hw->gpio_in & PHI2_MASK) ?
            pio_encode_jmp(0) : pio_encode_jmp(reu_bus_offset_phi2_low);
      hw_set_bits(&REU_PIO->ctrl, 1u << (PIO_CTRL_SM_ENABLE_LSB + REU_SM));
   }

   static REU_INLINE bool full(void) {
      return REU_PIO->fstat & (1u << (PIO_FSTAT_TXFULL_LSB + REU_SM));
   }

   static REU_INLINE bool empty(void) {
      bool e = REU_PIO->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + REU_SM));
      if (e)
         waiting = true;
      return e;
   }

   static REU_INLINE void read(uint32_t addr) {
      REU_PIO->txf[REU_SM] = REU_WORD_READ | addr;
   }

   static REU_INLINE void write(uint32_t addr, uint8_t data) {
      REU_PIO->txf[REU_SM] = REU_WORD_WRITE | addr | ((uint32_t)data << (PINROMDATA - PINROMADDR));
   }

   static REU_INLINE uint8_t done(void) {
      while (empty())
         ;
      on_time = waiting;
      waiting = false;
      return (uint8_t)REU_PIO->rxf[REU_SM];
   }

   static REU_INLINE void end(bool last_write) {
      // last cycle completed: stop in the PHI2 low phase that follows it. If
      // it ended some time ago (slow memory access), the phase may be almost
      // over: wait for the next one (idle cycle on the bus)
      if (!on_time)
         wait_high(PHI2);
      wait_low(PHI2);

      // last write done with BA low: the REC keeps the 6510 stopped until a
      // cycle with BA high has passed (BA still has the value of the last
      // cycle here)
      if (last_write && ba_write && !(sio_hw->gpio_in & BA_MASK)) {
         bool ba;
         do {
            wait_high(PHI2);
            busy_wait_at_least_cycles(20);
            ba = sio_hw->gpio_in & BA_MASK;
            wait_low(PHI2);
         } while (!ba);
      }
      hw_clear_bits(&REU_PIO->ctrl, 1u << (PIO_CTRL_SM_ENABLE_LSB + REU_SM));
      REU_PIO->sm[REU_SM].instr = PIO_MOV_PINDIRS_NULL;
      c64_dma_release();
   }
};

// core1: rest of the transfer, after the first cycle (see reu_go)
void reu_run(void);

/*
 * core1: transfer set in the registers, command cmd. Called in a PHI2 low
 * phase, right after the cycle that starts it; returns in a PHI2 low phase,
 * the 6510 runs again from the next cycle.
 * The first bus cycle must be queued before the next PHI2 rising edge
 * (~0.5 us after the end of the write cycle): this part is inline and short.
 * ba_low: consecutive cycles with BA low so far, the last one included (the
 * 6510 can still write in the first 3)
 */
static REU_INLINE void reu_go(uint8_t cmd, uint32_t ba_low) {
   ReuPioBus::ba_cycles = ba_low < 2 ? 2 - ba_low : 0;
   reu_first<ReuPioBus>(reu, cmd);
   reu_run();
}

// shell command (DEBUG build), args: rest of the command line (may be NULL)
//   reu               state
//   reu on | off      programs started with the REU or not, saved
//   reu basic         start BASIC with the REU
//   reu sample <ns>   see REU_SAMPLE_NS, from the next start
//   reu bawrite <on | off>   see REU_BA_WRITE, from the next start
void reu_shell(char *args);

#endif
