/*
 * REU emulation: bus master with the PIO, start and stop (see reu.h)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "hardware/structs/io_bank0.h"

#include "board.h"
#include "c64_interface.h"
#include "cartridge.h"
#include "psram.h"
#include "config.h"
#include "reu.h"

#define REU_ADDR_PINS      17          // A0-A15, R/W
#define REU_OUT_PINS       31          // up to D7

static_assert(GC_RW_PIN == GC_ADDR0_PIN + 16 && GC_DATA0_PIN == GC_ADDR0_PIN + 23 &&
              GC_DATA0_PIN + DATAWIDTH <= 32, "reu_bus.pio: GPIO layout");
static_assert(REU_SRAM_SIZE <= CRT_BUFFER_SIZE, "REU memory larger than crt_buf");

ReuState reu;
bool reu_enabled = true;

static bool reu_started;
static uint32_t reu_sample_ns = REU_SAMPLE_NS;
static bool reu_ba_write = REU_BA_WRITE;

void __attribute__((noinline)) __time_critical_func(reu_pins_to_pio)(void) {
   SET_DATA_MODE_IN
   for (uint32_t i = 0; i < DATAWIDTH; i++)
      io_bank0_hw->io[PINROMDATA + i].ctrl = GPIO_FUNC_PIO1;
}

void __attribute__((noinline, optimize("O3"))) __time_critical_func(reu_run)(void) {
   reu_transfer<ReuPioBus>(reu);
}

// delay of a loop of the program (5 times: out null, 2 / jmp !osre)
static void reu_set_delay(uint32_t first, uint32_t cycles) {
   uint32_t n = (cycles + 2) / 5;
   n = n < 2 ? 0 : n - 2;
   if (n > 62)
      n = 62;
   uint32_t a = n > 31 ? 31 : n;
   REU_PIO->instr_mem[first] = pio_encode_out(pio_null, 2) | pio_encode_delay(a);
   REU_PIO->instr_mem[first + 1] = pio_encode_jmp_not_osre(first) | pio_encode_delay(n - a);
}

void reu_init(void) {
   // the words of the FIFO hold addresses of the program: fixed offset
   if (GC_PHI2_PIN == reu_bus_PHI2) {
      pio_add_program_at_offset(REU_PIO, &reu_bus_program, 0);
      return;
   }

   // PHI2 on another GPIO: change the "wait gpio" instructions
   uint16_t code[32];
   for (uint32_t i = 0; i < reu_bus_program.length; i++) {
      code[i] = reu_bus_program.instructions[i];
      if ((code[i] & 0xE060) == 0x2000)
         code[i] = (code[i] & ~0x1F) | GC_PHI2_PIN;
   }
   pio_program_t program = reu_bus_program;
   program.instructions = code;
   pio_add_program_at_offset(REU_PIO, &program, 0);
}

uint32_t reu_size(void) {
   return psram_size() >= REU_PSRAM_SIZE ? REU_PSRAM_SIZE : REU_SRAM_SIZE;
}

// clear the PSRAM used by the REU; false: it does not keep the data
static bool reu_clear_psram(void) {

   volatile uint32_t *mem = (volatile uint32_t *)PSRAM_UNCACHED(0);
   for (uint32_t i = 0; i < REU_PSRAM_SIZE / 4; i++)
      mem[i] = 0;
   for (uint32_t i = 0; i < REU_PSRAM_SIZE / 4; i++) {
      for (int n = 0; mem[i] != 0; n++) {
         if (n == 8)
            return false;
         mem[i] = 0;
      }
   }
   return true;
}

void reu_start(void) {

   bool psram = reu_size() == REU_PSRAM_SIZE;
   if (psram && !reu_clear_psram()) {
      printf("E: REU: PSRAM check failed, SRAM used\n");
      psram = false;
   }
   if (psram) {
      reu_reset(reu, PSRAM_UNCACHED(0), REU_PSRAM_SIZE, true);
   } else {
      memset(REU_SRAM, 0, REU_SRAM_SIZE);
      reu_reset(reu, REU_SRAM, REU_SRAM_SIZE);
   }
   printf("REU: %lu KB (%s)\n", (unsigned long)(reu.size / 1024), psram ? "PSRAM" : "SRAM");

   pio_sm_set_enabled(REU_PIO, REU_SM, false);
   pio_sm_config c = reu_bus_program_get_default_config(0);
   sm_config_set_out_pins(&c, GC_ADDR0_PIN, REU_OUT_PINS);
   sm_config_set_in_pins(&c, PINROMDATA);
   sm_config_set_jmp_pin(&c, BA);
   sm_config_set_out_shift(&c, true, false, 32);
   sm_config_set_in_shift(&c, false, true, 8);
   sm_config_set_clkdiv_int_frac(&c, 1, 0);
   pio_sm_init(REU_PIO, REU_SM, 0, &c);      // FIFOs cleared

   // cycles from the PHI2 edge (as seen by the program: 2 cycles of input
   // synchronizer) to the instruction after "out pc"
   const uint32_t before = 2 + 8;
   uint32_t khz = clock_get_hz(clk_sys) / 1000;
   uint32_t sample = (uint32_t)((uint64_t)reu_sample_ns * khz / 1000000);
   uint32_t idle = (uint32_t)((uint64_t)340 * khz / 1000000);
   reu_set_delay(reu_bus_offset_do_read, sample - before);
   reu_set_delay(reu_bus_offset_hold, idle - before - 1);
   reu_set_delay(reu_bus_offset_do_idle, idle - before);

   REU_PIO->instr_mem[reu_bus_offset_ba_write] =
      (reu_ba_write ? pio_encode_jmp_not_y(0) : pio_encode_jmp(0)) | pio_encode_delay(31);
   ReuPioBus::ba_write = reu_ba_write;

   // X = idle cycle, no pin driven (Y: set by every transfer)
   pio_sm_put(REU_PIO, REU_SM, REU_WORD_IDLE);
   pio_sm_exec(REU_PIO, REU_SM, pio_encode_pull(false, true));
   pio_sm_exec(REU_PIO, REU_SM, pio_encode_mov(pio_x, pio_osr));
   pio_sm_exec(REU_PIO, REU_SM, PIO_MOV_PINDIRS_NULL);

   // register reads: D0-D7 only, see reu_drive()
   c = pio_get_default_sm_config();
   sm_config_set_out_pins(&c, PINROMDATA, DATAWIDTH);
   sm_config_set_out_shift(&c, true, false, 32);
   pio_sm_init(REU_PIO, REU_SM_REG, 0, &c);

   // the SIO still reads the pins given to the PIO
   for (uint32_t i = 0; i < REU_ADDR_PINS; i++)
      io_bank0_hw->io[GC_ADDR0_PIN + i].ctrl = GPIO_FUNC_PIO1;

   reu_started = true;
}

void reu_stop(void) {

   if (!reu_started)
      return;
   reu_started = false;

   c64_irq_set(false);

   // core1 may have been stopped during a transfer
   pio_sm_set_enabled(REU_PIO, REU_SM, false);
   pio_sm_exec(REU_PIO, REU_SM, PIO_MOV_PINDIRS_NULL);
   SET_DATA_MODE_IN
   for (uint32_t i = 0; i < REU_ADDR_PINS; i++)
      io_bank0_hw->io[GC_ADDR0_PIN + i].ctrl = GPIO_FUNC_SIO;
   for (uint32_t i = 0; i < DATAWIDTH; i++)
      io_bank0_hw->io[PINROMDATA + i].ctrl = GPIO_FUNC_SIO;
}

//
// shell
//

void reu_shell(char *args) {

   char *token = args ? strtok(args, " ") : NULL;

   if (token && strcmp(token, "basic") == 0) {
      run_basic_reu();
      return;
   }

   if (token && (strcmp(token, "on") == 0 || strcmp(token, "off") == 0)) {
      reu_enabled = strcmp(token, "on") == 0;
      printf("reu: %s\n", config_save() ? "saved" : "save FAILED");
   } else if (token && strcmp(token, "sample") == 0) {
      token = strtok(NULL, " ");
      uint32_t ns = token ? strtoul(token, NULL, 10) : 0;
      if (ns < REU_SAMPLE_MIN || ns > REU_SAMPLE_MAX) {
         printf("reu: sample needs a value %d-%d (ns)\n", REU_SAMPLE_MIN, REU_SAMPLE_MAX);
         return;
      }
      reu_sample_ns = ns;
   } else if (token && strcmp(token, "bawrite") == 0) {
      token = strtok(NULL, " ");
      if (!token || (strcmp(token, "on") != 0 && strcmp(token, "off") != 0)) {
         printf("reu: bawrite [on | off]\n");
         return;
      }
      reu_ba_write = strcmp(token, "on") == 0;
   } else if (token) {
      printf("usage: reu [on | off | basic | sample <ns> | bawrite <on | off>]\n");
      return;
   }

   uint32_t size = reu_started ? reu.size : reu_size();
   printf("reu: programs started %s the REU\n", reu_enabled ? "with" : "without");
   printf("reu: %s, %lu KB (%s), sample %lu ns (default %d), bawrite %s (used from the next start)\n",
          reu_started ? "on" : "off", (unsigned long)(size / 1024),
          size == REU_PSRAM_SIZE ? "PSRAM" : "SRAM",
          (unsigned long)reu_sample_ns, REU_SAMPLE_NS, reu_ba_write ? "on" : "off");
   if (reu_started) {
      printf("reu: %lu transfers, %lu bytes, %lu verify errors",
             (unsigned long)reu.transfers, (unsigned long)reu.bytes,
             (unsigned long)reu.verify_errors);
      if (reu.check)
         printf("\nreu: PSRAM: %lu retries, %lu errors", (unsigned long)reu.mem_retries,
                (unsigned long)reu.mem_errors);
      printf("\nreu: $DF00:");
      for (int i = 0; i < REU_REGS; i++)
         printf(" %02X", ((volatile uint8_t *)reu.regs)[i]);
      printf("\n");
   }
}
