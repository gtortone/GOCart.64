/*
 * WeAct Studio RP2350B Core with the 8 MB QSPI PSRAM (APS6404L) mounted, chip
 * select on GPIO 0 (WeAct board not modified)
 *
 * ONLY for the PCB with the C64 bus on GPIO 1-31: on the other ones GPIO 0 is
 * C64 A0, the chip select would drive it.
 *
 * Same as weact_rp2350b_core.h, plus the PSRAM chip select and with the C64
 * bus, NMI and button 2 on other GPIOs (GC_C64_BUS_GPIO1). The PSRAM is used
 * for the cartridge images larger than the SRAM buffer (EasyFlash, Ocean,
 * C64 Game System, Magic Desk, GMod2).
 */

#ifndef WEACT_RP2350B_CORE_PSRAM_BOARD
#define WEACT_RP2350B_CORE_PSRAM_BOARD

// the SDK CMake reads the pico_board_cmake_set lines of this file only: they
// repeat the ones of weact_rp2350b_core.h
pico_board_cmake_set(PICO_PLATFORM, rp2350)
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (16 * 1024 * 1024))
pico_board_cmake_set_default(PICO_RP2350_A2_SUPPORTED, 1)

// for board detection
#define WEACT_RP2350B_CORE_PSRAM

//------------- PSRAM ------------//
// QMI CS1 (XIP_CS1 is only on GPIO 0, 8, 19, 47). The PSRAM footprint on the
// bottom side has CS on GPIO 0: the C64 bus is on GPIO 1-31
#define GC_PSRAM_CS_PIN       0
#define GC_C64_BUS_GPIO1

#include "weact_rp2350b_core.h"

#endif
