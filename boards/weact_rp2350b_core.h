/*
 * WeAct Studio RP2350B Core, without PSRAM
 * (with PSRAM: weact_rp2350b_core_psram_cs47.h and weact_rp2350b_core_psram_cs0.h,
 * which include this file)
 */

#ifndef WEACT_RP2350B_CORE_BOARD
#define WEACT_RP2350B_CORE_BOARD

pico_board_cmake_set(PICO_PLATFORM, rp2350)

// for board detection
#define WEACT_RP2350B_CORE

#define RASPBERRYPI_PICO2

#define PICO_RP2350A 0     // 1 for RP2350A, 0 for RP2350B

#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1

#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (16 * 1024 * 1024))
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

pico_board_cmake_set_default(PICO_RP2350_A2_SUPPORTED, 1)
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

//------------- SPI0 -------------//
#define GC_SD_SPI             0
#define GC_SD_SPI_RX_PIN      36
#define GC_SD_SPI_CSN_PIN     37
#define GC_SD_SPI_SCK_PIN     34
#define GC_SD_SPI_TX_PIN      35
 
//------------- SPI1 -------------//
#define GC_EXT_SPI            1
#define GC_EXT_SPI_RX_PIN     40
#define GC_EXT_SPI_CSN_PIN    41
#define GC_EXT_SPI_SCK_PIN    42
#define GC_EXT_SPI_TX_PIN     43

//------------- I2C0 -------------//
#define GC_EXT_I2C            0
#define GC_EXT_I2C_SCL_PIN    41
#define GC_EXT_I2C_SDA_PIN    40

//------ cartridge interface -----//
// A0-A15, R/W, ROML, ROMH, IO1, IO2, PHI2, BA, D0-D7: 31 consecutive GPIOs in
// this order (reu_bus.pio, dma_bus.pio), all in the low GPIO bank
#ifdef GC_C64_BUS_GPIO1
// GPIO 1-31: GPIO 0 is the PSRAM chip select. NMI needs a 5 V tolerant GPIO
// (not GPIO 40-47)
#define GC_ADDR0_PIN          1
#define GC_RW_PIN             17
#define GC_ROML_PIN           18
#define GC_ROMH_PIN           19
#define GC_IO1_PIN            20
#define GC_IO2_PIN            21
#define GC_PHI2_PIN           22
#define GC_BA_PIN             23
#define GC_DATA0_PIN          24
#define GC_NMI_PIN            39
#else
// GPIO 0-30
#define GC_ADDR0_PIN          0
#define GC_RW_PIN             16
#define GC_ROML_PIN           17
#define GC_ROMH_PIN           18
#define GC_IO1_PIN            19
#define GC_IO2_PIN            20
#define GC_PHI2_PIN           21
#define GC_BA_PIN             22
#define GC_DATA0_PIN          23
#define GC_NMI_PIN            31
#endif
#define GC_IRQ_PIN            32
#define GC_RESET_PIN          33 
#define GC_DMA_PIN            38
#define GC_GAME_PIN           44
#define GC_EXROM_PIN          45

//------------- PSRAM ------------//
// GC_PSRAM_CS_PIN: set by weact_rp2350b_core_psram_cs47.h and _cs0.h (boards
// with the PSRAM). Without it GPIO 47 is not used
#if defined(GC_PSRAM_CS_PIN) && GC_PSRAM_CS_PIN >= GC_ADDR0_PIN && GC_PSRAM_CS_PIN < GC_DATA0_PIN + 8
#error "PSRAM chip select on a GPIO of the C64 bus"
#endif

//------------ buttons ----------//
#define GC_BUTTON1_PIN        46
#ifdef GC_C64_BUS_GPIO1
#define GC_BUTTON2_PIN        47
#else
#define GC_BUTTON2_PIN        39
#endif

//------------ debug ------------//
// UART1 on the free pins of the EXT SPI header (GPIO 40/41 are used by the
// I2C slave): GPIO 42/43 have UART1 TX/RX as auxiliary function (RP2350)
#define GC_DBG_UART_ID        1
#define GC_DBG_UART_TX_PIN    42
#define GC_DBG_UART_RX_PIN    43

#endif

