#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"

#include "board.h"
#include "c64_interface.h"
#include "filesystem.h"
#include "cartridge.h"
#include "menu.h"
#include "shell.h"
#include "config.h"
#include "psram.h"
#include "ext_spi.h"
#include "menu_sd.h"
#include "reu.h"

int main(void) {
   
   board_setup();
   psram_init();
   ext_spi_init();

   c64_set_exrom_game(1, 1);         // <no cartridge>
   c64_hold_reset();
   sleep_ms(250);
   c64_release_reset();

   // mount SD
   if(!filesystem_mount())
      printf("E: SD mount failed\n");
   else
      config_load();    // directory of the last launched file

   sleep_ms(500);

#ifdef DEBUG
   print_prompt(true);
#endif

   // file or BASIC command started at power on (they exclude each other).
   // Button 1 held: both are turned off
   bool started = false;
   if (autostart_file[0] || boot_cmd[0]) {
      if (button1_held()) {
         printf("autostart: turned off, button 1 held\n");
         autostart_file[0] = 0;
         boot_cmd[0] = 0;
         config_save();
      } else if (autostart_file[0]) {
         printf("autostart: %s\n", autostart_file);
         started = sd_run_autostart();
         if (!started) {
            printf("autostart: cannot be started\n");
            menu_autostart_failed();
         }
      } else {
         printf("autostart: command %s\n", boot_cmd);
         started = run_basic_cmd(boot_cmd, boot_run, boot_fastload, reu_enabled);
         if (!started) {
            printf("autostart: command cannot be started\n");
            menu_autostart_failed();
         }
      }
   }

   if (!started)
      run_launcher();

   // core1 is serving the cartridge: main() must never return
   // (exit() ends in a breakpoint loop -> HardFault without a debugger)
   while(true) {

      menu_loop();      // returns when the launcher has been stopped

      while(!launcher_running()) {
#ifdef DEBUG
         poll_shell();   // keep shell running after menu_loop()
#endif
         cart_poll();    // serve the running cartridge (EAPI)
         ext_spi_poll(); // CRT from the external controller
      }
   }

   return 0;
}

