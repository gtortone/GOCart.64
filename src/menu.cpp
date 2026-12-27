/*
 * Copyright (c) 2019-2025 Kim Jørgensen
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would be
 *    appreciated but is not required.
 * 2. Altered source versions must be plainly marked as such, and must not be
 *    misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 */

#include <cstdio>
#include <cstring>

#include "menu.h"
#include "menu_sd.h"
#include "menu_options.h"
#include "file_types.h"
#include "shell.h"
#include "cartridge.h"
#include "reu.h"
#include "config.h"
#include "ext_spi.h"

//
const MENU *menu;
CFG_FILE cfg_file;
extern SD_STATE sd_state;
extern uint8_t kff_ram[256];

static bool autostart_failed;
static uint8_t settings_boot_cmd_edited(void);

OPTIONS_STATE * build_options(const char *title, const char *message);
//

void menu_loop(void) {

   menu = sd_menu_init();
   char *search = sd_state.search;

   // shown instead of the directory: the launcher asks for it first
   if (autostart_failed) {
      autostart_failed = false;
      OPTIONS_STATE *options;
      if (autostart_file[0]) {
         options = build_options("Autostart", "The file cannot be started");
         const char *name = strrchr(autostart_file, '/');
         options_add_text_block(options, name ? name + 1 : autostart_file);
      } else {
         options = build_options("Autostart", "The boot command cannot be started");
      }
      options_add_text_block(options, "Hold button 1 at power on to turn it off");
      options_add_dir(options, "OK");
      options_show_later();
   }

   uint8_t cmd = CMD_MENU;
   //bool should_save_cfg = true;

   while (launcher_running()) {

      //printf("c64_set_command - cmd: 0x%X\n", cmd);
      c64_set_command(cmd);
      uint8_t reply;
      while (!c64_get_reply(cmd, &reply)) {
      
#ifdef DEBUG
         // keep shell alive
         poll_shell();

         // a cartridge started from the shell stops the launcher:
         // no reply will come, leave the menu
         if (!launcher_running())
            return;
#endif

         // a CRT received from the external controller has been started (or
         // the launcher has been started again): leave the menu
         if (ext_spi_poll())
            return;

         /*
         if (usb_gotc()) {
            cfg_file.boot_type = CFG_USB;
            should_save_cfg = false;
            cmd = CMD_WAIT_SYNC;
            c64_disable();
            break;
         }
         */
      }

      if (cmd == CMD_WAIT_SYNC)
         break;

      uint8_t data;
      switch (reply) {

         case REPLY_OK:
            cmd = CMD_NONE;
            break;

         case REPLY_DIR:
            //printf("menu: waiting for search string...\n");
            c64_receive_string(search);
            convert_to_ascii(search, (uint8_t *)search, SEARCH_LENGTH+1);
            cmd = menu->dir(menu->state);
            //printf("menu_loop: menu->dir, search: %s, goto cmd: %d\n", search, cmd);
            break;

         case REPLY_DIR_ROOT:
            cmd = menu->dir_up(menu->state, true);
            //printf("menu_loop: menu->dir_root\n");
            break;

         case REPLY_DIR_UP:
            cmd = menu->dir_up(menu->state, false);
            //printf("menu_loop: menu->dir_up\n");
            break;

         case REPLY_DIR_PREV_PAGE:
            cmd = menu->prev_page(menu->state);
            //printf("menu_loop: menu->prev_page\n");
            break;

         case REPLY_DIR_NEXT_PAGE:
            cmd = menu->next_page(menu->state);
            //printf("menu_loop: menu->next_page\n");
            break;

         case REPLY_SELECT:
            data = c64_receive_byte();
            cmd = menu->select(menu->state, data & 0xc0, data & 0x3f);
            //printf("menu_loop: menu->select\n");
            break;

         case REPLY_SETTINGS:       // F5
            cmd = handle_settings();
            break;

         case REPLY_BASIC:          // F7
            run_basic_reu();
            cmd = CMD_WAIT_SYNC;
            break;

         case REPLY_KILL:           // F8
            run_basic();
            cmd = CMD_WAIT_SYNC;
            break;

         case REPLY_RESET:          // RUN/STOP
            cmd = sd_menu_reload();
            break;

         case REPLY_TEXT:           // boot command edited (F5)
            cmd = settings_boot_cmd_edited();
            break;

         default:
            cmd = CMD_NONE;
            break;
      }
   }

   /*
   c64_interface(false);
   if (should_save_cfg)
     save_cfg();
   */
}

OPTIONS_STATE * build_options(const char *title, const char *message) {

   OPTIONS_STATE *options = options_init(title);
   options_add_empty(options);
   options_add_text_block(options, message);

   return options;
}

uint8_t handle_unsupported_ex(const char *title, const char *message, const char *file_name) {

   OPTIONS_STATE *options = build_options(title, message);

   options_add_text_block(options, file_name);
   options_add_dir(options, "OK");

   return handle_options();
}

uint8_t handle_unsupported(const char *file_name) {

    return handle_unsupported_ex("Unsupported", "File is not supported or invalid", file_name);
}

// options of a program (SHIFT+RETURN)
uint8_t handle_file_options(const char *file_name, uint8_t file_type, uint8_t element_no) {

   (void)file_type;     // programs only, for now

   OPTIONS_STATE *options = build_options("File Options", file_name);
   options_add_select(options, "Run", SELECT_FLAG_ACCEPT, element_no);
   options_add_select(options, reu_enabled ? "Run without REU" :
                      reu_size() >= 1024 * 1024 ? "Run with REU support (1 MB)" :
                      "Run with REU support (256K)", SELECT_FLAG_ACCEPT | SELECT_FLAG_REU_INVERT, element_no);
   options_add_dir(options, "Cancel");

   return handle_options();
}

//
// settings (F5): every change is saved at once in the configuration file
//

static void settings_reu_text(OPTIONS_ELEMENT *element) {
   char text[ELEMENT_LENGTH];
   snprintf(text, sizeof(text), "REU for the programs: %s",
            !reu_enabled ? "off" : reu_size() >= 1024 * 1024 ? "on (1 MB)" : "on (256K)");
   options_element_text(element, text);
}

static void settings_clean_text(OPTIONS_ELEMENT *element) {
   options_element_text(element, c64_clean_is_enabled() ? "Clear the C64 before a start: on" :
                                                          "Clear the C64 before a start: off");
}

static uint8_t settings_changed(void) {
   if (!config_save())
      return handle_unsupported_ex("Settings", "The settings cannot be saved", CONFIG_FILE);
   return menu->dir(menu->state);      // show the new value
}

static uint8_t settings_reu_change(OPTIONS_STATE *state, OPTIONS_ELEMENT *element, uint8_t flags) {
   (void)state;
   (void)flags;
   reu_enabled = !reu_enabled;
   settings_reu_text(element);
   return settings_changed();
}

static uint8_t settings_clean_change(OPTIONS_STATE *state, OPTIONS_ELEMENT *element, uint8_t flags) {
   (void)state;
   (void)flags;
   c64_clean_enable(!c64_clean_is_enabled());
   settings_clean_text(element);
   return settings_changed();
}

//
// boot command (F5): BASIC line typed at power on, see boot_cmd in config.h.
// boot_cmd holds the line as seen on the BASIC screen (uppercase: normal
// letters); in the launcher (lowercase character set) the normal letters are
// the unshifted ones, PETSCII $41-$5A, and the graphic ones $C1-$DA.
//

static void settings_boot_cmd_text(OPTIONS_ELEMENT *element) {
   // shown as in the editor: normal letters lowercase
   char text[ELEMENT_LENGTH];
   const char *prefix = "Boot command: ";
   size_t len = strlen(prefix);
   memcpy(text, prefix, len);
   if (!boot_cmd[0]) {
      memcpy(text + len, "none", 5);
   } else {
      size_t room = ELEMENT_LENGTH - 2 - len;     // shown characters
      size_t cmd_len = strlen(boot_cmd);
      bool cut = cmd_len > room;
      if (cut)
         cmd_len = room - 2;
      for (size_t i=0; i<cmd_len; i++) {
         char c = boot_cmd[i];
         if (c >= 'A' && c <= 'Z')
            c += 0x20;
         else if (c >= 'a' && c <= 'z')
            c -= 0x20;
         text[len++] = c;
      }
      if (cut) {
         text[len++] = '.';
         text[len++] = '.';
      }
      text[len] = 0;
   }
   options_element_text(element, text);
}

static_assert(CONFIG_BOOT_CMD_MAX == EDIT_TEXT_LENGTH, "boot command: one launcher edit line");

// F5 line of the boot command, updated when the edited text comes back
static OPTIONS_ELEMENT *boot_cmd_element;

static void settings_boot_run_text(OPTIONS_ELEMENT *element) {
   options_element_text(element, boot_run ? "RUN after the command: on" :
                                            "RUN after the command: off");
}

// RETURN on the boot command line: the launcher edits it (CMD_EDIT_TEXT),
// the new text comes back with REPLY_TEXT
static uint8_t settings_boot_cmd_change(OPTIONS_STATE *state, OPTIONS_ELEMENT *element, uint8_t flags) {
   (void)state;
   (void)flags;
   boot_cmd_element = element;
   char text[CONFIG_BOOT_CMD_MAX + 1];
   uint16_t len = 0;
   for (const char *s = boot_cmd; *s && len < CONFIG_BOOT_CMD_MAX; s++) {
      char c = *s;
      if (c >= 'a' && c <= 'z')
         c = (char)(c - 0x20 + 0x80);      // graphic: SHIFT + letter
      text[len++] = c;
   }
   text[len++] = 0;
   c64_send_data(&len, 2);                 // as c64_send_petscii
   c64_send_data(text, len);
   return CMD_EDIT_TEXT;
}

static uint8_t settings_boot_cmd_edited(void) {
   char text[256];                         // size byte from the launcher
   c64_receive_string(text);
   size_t len = 0;
   for (const char *s = text; *s && len < CONFIG_BOOT_CMD_MAX; s++) {
      uint8_t c = (uint8_t)*s;
      if (c >= 0xc1 && c <= 0xda)
         c = c - 0x80 + 0x20;              // graphic: lowercase
      else if (c >= 0x61 && c <= 0x7a)
         ;                                 // graphic (as sent): lowercase
      else if (c < 0x20 || c > 0x5f)
         c = ' ';
      boot_cmd[len++] = (char)c;
   }
   boot_cmd[len] = 0;
   if (boot_cmd[0])
      autostart_file[0] = 0;               // one action at power on
   printf("settings: boot command '%s'\n", boot_cmd);
   if (boot_cmd_element)
      settings_boot_cmd_text(boot_cmd_element);
   return settings_changed();              // the F5 page shows the new text
}

static void settings_fastload_text(OPTIONS_ELEMENT *element) {
   options_element_text(element, boot_fastload ? "Fast LOAD (JiffyDOS): on" :
                                                 "Fast LOAD (JiffyDOS): off");
}

static uint8_t settings_fastload_change(OPTIONS_STATE *state, OPTIONS_ELEMENT *element, uint8_t flags) {
   (void)state;
   (void)flags;
   boot_fastload = !boot_fastload;
   settings_fastload_text(element);
   return settings_changed();
}

static uint8_t settings_boot_run_change(OPTIONS_STATE *state, OPTIONS_ELEMENT *element, uint8_t flags) {
   (void)state;
   (void)flags;
   boot_run = !boot_run;
   settings_boot_run_text(element);
   return settings_changed();
}

void menu_autostart_failed(void) {
   autostart_failed = true;
}

//
// options of a CRT/ROM/BIN file (SHIFT+RETURN)
//

static char autostart_candidate[CONFIG_AUTOSTART_MAX];

static void autostart_option_text(OPTIONS_ELEMENT *element) {
   options_element_text(element, strcmp(autostart_file, autostart_candidate) == 0 ?
                                 "Start at power on: on" : "Start at power on: off");
}

static uint8_t autostart_option_change(OPTIONS_STATE *state, OPTIONS_ELEMENT *element, uint8_t flags) {
   (void)state;
   (void)flags;
   if (strcmp(autostart_file, autostart_candidate) == 0) {
      autostart_file[0] = 0;
   } else {
      strcpy(autostart_file, autostart_candidate);
      boot_cmd[0] = 0;                     // one action at power on
   }
   autostart_option_text(element);
   return settings_changed();
}

uint8_t handle_autostart_options(const char *file_name, uint8_t element_no) {

   // full path of the file
   size_t len = strlen(cfg_file.path);
   size_t name_len = strlen(file_name);
   bool slash = len == 0 || cfg_file.path[len - 1] != '/';
   if (len + slash + name_len >= sizeof(autostart_candidate))
      return handle_unsupported_ex("File Options", "The path is too long for the autostart", file_name);
   memcpy(autostart_candidate, cfg_file.path, len);
   if (slash)
      autostart_candidate[len++] = '/';
   memcpy(autostart_candidate + len, file_name, name_len + 1);

   OPTIONS_STATE *options = build_options("File Options", file_name);
   options_add_select(options, "Run", SELECT_FLAG_ACCEPT, element_no);
   autostart_option_text(options_add_element(options, autostart_option_change));
   options_add_dir(options, "Back");

   return handle_options();
}

uint8_t handle_settings(void) {

   OPTIONS_STATE *options = build_options("Settings", "RETURN changes a value");
   settings_reu_text(options_add_element(options, settings_reu_change));
   settings_clean_text(options_add_element(options, settings_clean_change));
   settings_boot_cmd_text(options_add_element(options, settings_boot_cmd_change));
   settings_boot_run_text(options_add_element(options, settings_boot_run_change));
   settings_fastload_text(options_add_element(options, settings_fastload_change));
   options_add_dir(options, "Back");

   return handle_options();
}

/*
uint8_t handle_unsupported_warning(const char *message, const char *file_name, uint8_t element_no) {

   OPTIONS_STATE *options = build_options("Unsupported", message);

   options_add_text_block(options, file_name);
   options_add_dir(options, "Cancel");
   options_add_select(options, "Continue", SELECT_FLAG_ACCEPT, element_no);

   return handle_options();
}

uint8_t handle_unsaved_crt(const char *file_name, void (*handle_save)(uint8_t)) {
   OPTIONS_STATE *options = build_options("Unsaved changes", "How do you want to save the changes to CRT?");
   options_add_text_block(options, file_name);
   options_add_callback(options, handle_save, "Overwrite file", SELECT_FLAG_OVERWRITE);
   options_add_callback(options, handle_save, "New file", 0);
   options_add_dir(options, "Cancel");

   return handle_options();
}

uint8_t handle_upgrade_menu(const char *firmware, uint8_t element_no) {

   OPTIONS_STATE *options = build_options("Firmware Upgrade", "This will upgrade the firmware to");
   options_add_text_block(options, firmware);
   options_add_select(options, "Upgrade", SELECT_FLAG_ACCEPT, element_no);
   options_add_dir(options, "Cancel");
   return handle_options();
}
*/

const char * to_petscii_pad(char *dest, const char *src, uint8_t size) {

   for (uint8_t i=0; i<size; i++) {
      char c = *src;
      if (c) {
         src++;
         *dest++ = ascii_to_petscii(c);
      } else {
         *dest++ = ' ';  // Pad with space
     }
   }
   return src;
}

bool format_path(char *buf, bool include_file) {

   bool in_root = false;
   *buf++ = ' ';

   uint16_t len;
   for (len = 0; len < sizeof(cfg_file.path) && cfg_file.path[len]; len++)
      buf[len] = cfg_file.path[len];

   if (include_file) {
      
      char *filename = cfg_file.file;
      if (len > 1 && *filename)
         buf[len++] = '/';

      for (; *filename; len++)
         buf[len] = *filename++;
   }
   buf[len] = 0;

   uint16_t index = 0;
   if (len == 0) {
      buf[0] = '.';
      buf[1] = 0;
   }
   else if (len > DIR_NAME_LENGTH-1) {
      index = len - (DIR_NAME_LENGTH-1);
      buf[index] = '.';
      buf[index+1] = '.';
   } else if (len == 1 && buf[0] == '/') {
      in_root = true;
   }

   to_petscii_pad(buf, buf + index, DIR_NAME_LENGTH-1);
   return in_root;
}

void send_page_end(void) {
   scratch_buf[0] = 0;
   c64_send_data(scratch_buf, ELEMENT_LENGTH);
}

uint8_t handle_page_end(void) {
   send_page_end();
   return CMD_READ_DIR_PAGE;
}
