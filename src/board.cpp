
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/structs/xip.h"

#include "hardware/structs/clocks.h"
#include "hardware/structs/pll.h"
#include "hardware/structs/xip_ctrl.h"

#include "board.h"
#include "c64_interface.h"
#include "reu.h"
#include "debug.h"

void board_setup(void) {

   // standard overclock
   set_sys_clock_khz(250000, true);    // EasyFlash works
   //
   // EasyFlash cartridge overclock
   //vreg_set_voltage(VREG_VOLTAGE_1_20);
   //sleep_ms(300);
   //set_sys_clock_khz(330000, true);

   // peripheral clock (SPI, UART): 125 MHz from the system clock. The SPI
   // slave accepts SCK up to clk_peri / 12 (10.4 MHz, 4 MHz with the default
   // 48 MHz)
   clock_configure(clk_peri, 0,
                   CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,
                   250 * MHZ, 125 * MHZ);

#ifdef DEBUG
   #ifdef PICO_UART_CONSOLE
      // TX only when UART_RX is -1 (the shell input is on USB)
      gpio_set_function(UART_TX, UART_FUNCSEL_NUM(UART_ID, UART_TX));
      #if GC_DBG_UART_RX_PIN >= 0
      gpio_set_function(UART_RX, UART_FUNCSEL_NUM(UART_ID, UART_RX));
      #endif
      stdio_uart_init_full(UART_ID, 115200, UART_TX, UART_RX);
   #endif
   stdio_init_all();
   sleep_ms(500);
#endif

   gpio_init(PHI2);
   gpio_disable_pulls(PHI2);
   gpio_set_dir(PHI2, GPIO_IN);

   gpio_init(ROML);
   gpio_disable_pulls(ROML);
   gpio_set_dir(ROML, GPIO_IN);

   gpio_init(ROMH);
   gpio_disable_pulls(ROMH);
   gpio_set_dir(ROMH, GPIO_IN);

   gpio_init(IO1);
   gpio_disable_pulls(IO1);
   gpio_set_dir(IO1, GPIO_IN);

   gpio_init(IO2);
   gpio_disable_pulls(IO2);
   gpio_set_dir(IO2, GPIO_IN);

   gpio_init(RW);
   gpio_disable_pulls(RW);
   gpio_set_dir(RW, GPIO_IN);

   gpio_init(BA);
   gpio_disable_pulls(BA);
   gpio_set_dir(BA, GPIO_IN);

   // NMI: open drain like DMA and IRQ (c64_nmi_set)
   gpio_init(NMI);
   gpio_disable_pulls(NMI);
   gpio_put(NMI, 0);
   gpio_set_dir(NMI, GPIO_IN);

   gpio_init(EXROM);
   gpio_disable_pulls(EXROM);
   gpio_set_dir(EXROM, GPIO_OUT);

   gpio_init(GAME);
   gpio_disable_pulls(GAME);
   gpio_set_dir(GAME, GPIO_OUT);

   gpio_init(RESET);
   gpio_set_dir(RESET, GPIO_OUT);

   // DMA: connected directly to the expansion port (pull-up to 5 V on the
   // C64): open drain, output 0 when asserted (c64_dma_assert), else input
   gpio_init(DMA);
   gpio_disable_pulls(DMA);
   gpio_put(DMA, 0);
   gpio_set_dir(DMA, GPIO_IN);

   // IRQ: connected directly too, open drain (c64_irq_set)
   gpio_init(IRQ);
   gpio_disable_pulls(IRQ);
   gpio_put(IRQ, 0);
   gpio_set_dir(IRQ, GPIO_IN);

   c64_dma_bus_init();
   reu_init();

   gpio_init_mask(ADDR_GPIO_MASK | DATA_GPIO_MASK);
   gpio_set_dir_in_masked(ADDR_GPIO_MASK | DATA_GPIO_MASK);

   // no pulls on the C64 bus: the RP2350 pads have a pull-down enabled at
   // reset, which would pull the data bus towards 0 when nobody drives it
   for(int i=0; i<ADDRWIDTH; i++) {
      gpio_disable_pulls(PINROMADDR+i);
   }

   for(int i=0; i<DATAWIDTH; i++) {
      gpio_disable_pulls(PINROMDATA+i);
   }

   // set DATA lines (D0...D7) as input
   SET_DATA_MODE_IN

   // button 1 closes to GND
   gpio_init(BUTTON1);
   gpio_pull_up(BUTTON1);
}

#define BUTTON_DEBOUNCE_US    10000

bool button1_pressed(void) {

   static bool pressed;          // debounced state
   static uint32_t since;        // time of the last sample equal to it

   bool now = !gpio_get(BUTTON1);
   uint32_t t = time_us_32();

   if (now == pressed) {
      since = t;
      return false;
   }
   if (t - since < BUTTON_DEBOUNCE_US)
      return false;

   pressed = now;
   since = t;
   return pressed;
}
