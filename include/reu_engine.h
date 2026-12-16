#ifndef REU_ENGINE_H
#define REU_ENGINE_H

/*
 * REU (RAM Expansion Unit, Commodore 1764/1750): registers and transfers of
 * the REC 8726 DMA controller.
 *
 * No Pico SDK dependency: the bus cycles are done by a Bus class (reu.cpp:
 * PIO, see reu_bus.pio), so this file can be compiled and tested on a PC.
 *
 * Registers ($DF00-$DF0A, repeated every 32 bytes):
 *   $DF00 R   status: bit 7 interrupt pending, 6 end of block, 5 verify
 *             error (bits 7-5 cleared by the read), 4 = 1 (256K chips)
 *   $DF01 RW  command: bit 7 execute, 5 autoload, 4 = 1 start now / 0 start
 *             at the next write to $FF00, 1-0 type (see REU_TYPE_*)
 *   $DF02/03  C64 address
 *   $DF04/05  REU address, $DF06 REU bank
 *   $DF07/08  length (0: 64K)
 *   $DF09     interrupt mask: bit 7 enable, 6 end of block, 5 verify error
 *   $DF0A     address control: bit 7 C64 address fixed, 6 REU address fixed
 *
 * The C64 and REU addresses and the length have a second latch, loaded by the
 * writes: a write of one half loads both halves again from it, and so does
 * the end of a transfer with the autoload bit set.
 */

#include <stdint.h>

#define REU_INLINE   inline __attribute__((always_inline))

// status
#define REU_STATUS_IRQ        0x80
#define REU_STATUS_END        0x40
#define REU_STATUS_VERIFY     0x20
#define REU_STATUS_256K       0x10

// command
#define REU_CMD_EXECUTE       0x80
#define REU_CMD_AUTOLOAD      0x20
#define REU_CMD_NO_FF00       0x10
#define REU_CMD_TYPE          0x03

#define REU_TYPE_STASH        0x00     // C64 -> REU
#define REU_TYPE_FETCH        0x01     // REU -> C64
#define REU_TYPE_SWAP         0x02     // C64 <-> REU
#define REU_TYPE_VERIFY       0x03     // compare

// address control
#define REU_FIX_C64           0x80
#define REU_FIX_REU           0x40

#define REU_REGS              11
#define REU_REG_MASK          0x1F

// The REC increments 19 address bits: an address wraps inside its 512K
#define REU_REC_MASK          0x7FFFFu

struct ReuState {

   volatile uint8_t *mem;  // REU memory
   bool check;             // every access is checked by a second read (PSRAM)
   uint32_t size;          // bytes (power of two, >= 256K)
   uint32_t addr_mask;     // address bits decoded (512K for a smaller REU:
                           // the missing half reads $FF, like a 1764)

   // register values read by the C64, always up to date
   uint8_t regs[REU_REG_MASK + 1];

   uint16_t c64_addr, c64_latch;
   uint32_t reu_addr, reu_latch;    // bank << 16 | address
   uint16_t len, len_latch;
   uint8_t first;          // byte at reu_addr, read in advance (reu_prefetch)
   bool armed;             // execute written, waiting for a write to $FF00

   // diagnostics, read by core0
   volatile uint32_t transfers;
   volatile uint32_t bytes;
   volatile uint32_t verify_errors;
   volatile uint32_t mem_retries;      // accesses repeated after the check
   volatile uint32_t mem_errors;       // still wrong after the retries
};

static REU_INLINE void reu_show_addr(ReuState &r) {
   r.regs[2] = r.c64_addr;
   r.regs[3] = r.c64_addr >> 8;
   r.regs[4] = r.reu_addr;
   r.regs[5] = r.reu_addr >> 8;
   r.regs[6] = (r.reu_addr >> 16) | 0xF8;    // bits 7-3 cannot be read back
   r.regs[7] = r.len;
   r.regs[8] = r.len >> 8;
}

// registers after a reset of the C64 (also called by core1: no loops, that the
// compiler could replace with library calls in flash)
static REU_INLINE void reu_reset_regs(ReuState &r) {
   r.regs[0] = REU_STATUS_256K;
   r.regs[1] = REU_CMD_NO_FF00;
   r.regs[9] = 0x1F;
   r.regs[10] = 0x3F;
   r.c64_addr = r.c64_latch = 0;
   r.reu_addr = r.reu_latch = 0;
   r.len = r.len_latch = 0xFFFF;
   r.armed = false;
   reu_show_addr(r);
}

static REU_INLINE bool reu_irq_pending(const ReuState &r) {
   return r.regs[0] & REU_STATUS_IRQ;
}

// power-on state (the memory is not changed)
static inline void reu_reset(ReuState &r, uint8_t *mem, uint32_t size, bool check = false) {

   r.mem = mem;
   r.check = check;
   r.size = size;
   r.addr_mask = (size < 512 * 1024 ? 512 * 1024 : size) - 1;

   for (uint32_t i = 0; i <= REU_REG_MASK; i++)
      r.regs[i] = 0xFF;
   r.transfers = 0;
   r.bytes = 0;
   r.verify_errors = 0;
   r.mem_retries = 0;
   r.mem_errors = 0;
   r.first = mem[0];
   reu_reset_regs(r);
}

// interrupt pending bit, after a change of the status or of the mask
static REU_INLINE void reu_update_irq(ReuState &r) {
   uint8_t mask = r.regs[9];
   if ((mask & 0x80) && (r.regs[0] & mask & (REU_STATUS_END | REU_STATUS_VERIFY)))
      r.regs[0] |= REU_STATUS_IRQ;
}

// register read by the C64, at the end of the cycle (the value is regs[reg])
static REU_INLINE void reu_read_done(ReuState &r, uint32_t reg) {
   if (reg == 0)
      r.regs[0] &= ~(REU_STATUS_IRQ | REU_STATUS_END | REU_STATUS_VERIFY);
}

// register write; true: start the transfer now
static REU_INLINE bool reu_write(ReuState &r, uint32_t reg, uint8_t data) {

   switch (reg) {

      case 1:
         r.regs[1] = data;
         if (data & REU_CMD_EXECUTE) {
            r.armed = !(data & REU_CMD_NO_FF00);
            return !r.armed;
         }
         r.armed = false;
         return false;

      case 2:
         r.c64_addr = r.c64_latch = (r.c64_latch & 0xFF00) | data;
         break;
      case 3:
         r.c64_addr = r.c64_latch = (r.c64_latch & 0x00FF) | (data << 8);
         break;

      // the bank is a separate latch: not changed by the address writes
      case 4:
         r.reu_latch = (r.reu_latch & 0xFFFF00) | data;
         r.reu_addr = (r.reu_addr & 0xFF0000) | (r.reu_latch & 0xFFFF);
         break;
      case 5:
         r.reu_latch = (r.reu_latch & 0xFF00FF) | ((uint32_t)data << 8);
         r.reu_addr = (r.reu_addr & 0xFF0000) | (r.reu_latch & 0xFFFF);
         break;
      case 6: {
         uint32_t bank = ((uint32_t)data << 16) & r.addr_mask;
         r.reu_latch = (r.reu_latch & 0xFFFF) | bank;
         r.reu_addr = (r.reu_addr & 0xFFFF) | bank;
         break;
      }

      case 7:
         r.len = r.len_latch = (r.len_latch & 0xFF00) | data;
         break;
      case 8:
         r.len = r.len_latch = (r.len_latch & 0x00FF) | (data << 8);
         break;

      case 9:
         r.regs[9] = data | 0x1F;
         reu_update_irq(r);
         return false;
      case 10:
         r.regs[10] = data | 0x3F;
         return false;

      default:
         return false;
   }

   reu_show_addr(r);
   return false;
}

#define REU_MEM_TRIES   4

static REU_INLINE uint8_t reu_mem_read(ReuState &r, uint32_t a) {
   a &= r.addr_mask;
   if (a >= r.size)
      return 0xFF;
   uint8_t v = r.mem[a];
   if (r.check) {
      // read until two reads agree
      uint8_t w = r.mem[a];
      for (int n = 0; w != v; n++) {
         r.mem_retries = r.mem_retries + 1;
         if (n == REU_MEM_TRIES) {
            r.mem_errors = r.mem_errors + 1;
            break;
         }
         v = w;
         w = r.mem[a];
      }
   }
   return v;
}

static REU_INLINE void reu_mem_write(ReuState &r, uint32_t a, uint8_t v) {
   a &= r.addr_mask;
   if (a >= r.size)
      return;
   r.mem[a] = v;
   if (r.check) {
      for (int n = 0; r.mem[a] != v; n++) {
         r.mem_retries = r.mem_retries + 1;
         if (n == REU_MEM_TRIES) {
            r.mem_errors = r.mem_errors + 1;
            break;
         }
         r.mem[a] = v;
      }
   }
}

static REU_INLINE uint32_t reu_next(uint32_t a, uint32_t step) {
   return (a & ~REU_REC_MASK) | ((a + step) & REU_REC_MASK);
}

// Read the first byte of the next transfer in advance: the REC starts in the
// cycle after the command, too early for a PSRAM access. To be called when the
// REU address or the memory may have changed: after a write to $DF04-$DF06
// and after a transfer
static REU_INLINE void reu_prefetch(ReuState &r) {
   r.first = reu_mem_read(r, r.reu_addr);
}

/*
 * Transfer: the C64 is stopped from begin() to end(). Bus interface:
 *
 *   static void begin()               stop the 6510, get the bus
 *   static bool full()                no room for another cycle
 *   static void read(addr)            queue a C64 read cycle
 *   static void write(addr, data)     queue a C64 write cycle
 *   static bool empty()               no cycle completed
 *   static uint8_t done()             wait for the next completed cycle (in
 *                                     order), data of a read cycle
 *   static void end(last_write)       release the bus and the 6510 in the PHI2
 *                                     low phase after the last cycle, or
 *                                     after a next one if called late.
 *                                     last_write: end of a fetch
 *
 * One C64 cycle per queued cycle; a cycle with an empty queue is lost but
 * harmless (idle cycle on the bus). Cycles taken by the VIC-II are skipped
 * by the Bus.
 */

// stop the 6510 and queue the first cycle: it must be ready at the next PHI2
// phase. To be called before reu_transfer()
template <typename Bus>
static REU_INLINE void reu_first(ReuState &r, uint8_t cmd) {

   Bus::begin();
   if ((cmd & REU_CMD_TYPE) == REU_TYPE_FETCH)
      Bus::write(r.c64_addr, r.first);
   else
      Bus::read(r.c64_addr);

   r.regs[1] = cmd;
   r.armed = false;
}

template <typename Bus>
static REU_INLINE void reu_transfer(ReuState &r) {

   const uint8_t cmd = r.regs[1];
   uint32_t ca = r.c64_addr;
   const uint32_t cstep = (r.regs[10] & REU_FIX_C64) ? 0 : 1;
   const uint32_t rstep = (r.regs[10] & REU_FIX_REU) ? 0 : 1;
   uint32_t ra = r.reu_addr;
   const uint32_t total = r.len ? r.len : 0x10000;
   uint32_t left = total;           // bytes not transferred yet
   uint8_t status = REU_STATUS_END;

   // stash: the last byte is stored after the release of the bus, that must
   // not wait for the memory
   bool store = false;
   uint32_t store_addr = 0;
   uint8_t store_data = 0;

   switch (cmd & REU_CMD_TYPE) {

      case REU_TYPE_STASH: {
         uint32_t todo = total - 1; // cycles not queued yet
         ca += cstep;
         while (left) {
            if (todo && !Bus::full()) {
               Bus::read(ca & 0xFFFF);
               ca += cstep;
               todo--;
            }
            if (!Bus::empty()) {
               uint8_t v = Bus::done();
               if (left > 1) {
                  reu_mem_write(r, ra, v);
               } else {
                  store = true;
                  store_addr = ra;
                  store_data = v;
               }
               ra = reu_next(ra, rstep);
               left--;
            }
         }
         break;
      }

      case REU_TYPE_FETCH: {
         uint32_t todo = total - 1;
         ca += cstep;
         ra = reu_next(ra, rstep);
         while (left) {
            if (todo && !Bus::full()) {
               Bus::write(ca & 0xFFFF, reu_mem_read(r, ra));
               ca += cstep;
               ra = reu_next(ra, rstep);
               todo--;
            }
            if (!Bus::empty()) {
               Bus::done();
               left--;
            }
         }
         break;
      }

      case REU_TYPE_SWAP: {
         // two cycles per byte: C64 read, C64 write
         uint8_t v = r.first;
         Bus::write(ca & 0xFFFF, v);
         while (left) {
            reu_mem_write(r, ra, Bus::done());     // read cycle
            ca += cstep;
            ra = reu_next(ra, rstep);
            // next byte queued during the write cycle of this one
            if (left > 1) {
               Bus::read(ca & 0xFFFF);
               v = reu_mem_read(r, ra);
               Bus::write(ca & 0xFFFF, v);
            }
            Bus::done();                           // write cycle
            left--;
         }
         break;
      }

      case REU_TYPE_VERIFY: {
         bool equal = true;
         while (left && equal) {
            uint8_t v = reu_mem_read(r, ra);       // during the C64 read
            equal = Bus::done() == v;
            ca += cstep;
            ra = reu_next(ra, rstep);
            left--;
            if (left && equal)
               Bus::read(ca & 0xFFFF);
         }
         if (!equal) {
            r.verify_errors = r.verify_errors + 1;
            status = REU_STATUS_VERIFY;
            if (left == 0) {
               status |= REU_STATUS_END;
            } else {
               // the REC reads one more byte; the end of block bit is set
               // too if it is the last one and it is equal
               Bus::read(ca & 0xFFFF);
               uint8_t v = reu_mem_read(r, ra);
               if (Bus::done() == v && left == 1)
                  status |= REU_STATUS_END;
            }
         }
         break;
      }
   }

   Bus::end((cmd & REU_CMD_TYPE) == REU_TYPE_FETCH);

   if (store)
      reu_mem_write(r, store_addr, store_data);

   r.transfers = r.transfers + 1;
   r.bytes = r.bytes + (total - left);

   if (cmd & REU_CMD_AUTOLOAD) {
      r.c64_addr = r.c64_latch;
      r.reu_addr = r.reu_latch;
      r.len = r.len_latch;
   } else {
      r.c64_addr = ca;
      r.reu_addr = ra & r.addr_mask;
      r.len = left ? left : 1;      // the length counter stops at 1
   }
   r.armed = false;
   r.regs[1] = (cmd & ~REU_CMD_EXECUTE) | REU_CMD_NO_FF00;
   r.regs[0] |= status;
   reu_update_irq(r);
   reu_show_addr(r);
}

#endif
