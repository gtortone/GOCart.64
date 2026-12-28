#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"

#include "ef_save.h"
#include "cartridge.h"
#include "filesystem.h"

/*
 * EasyFlash save file (see ef_save.h)
 *
 * Changes made by the cartridge through the EAPI (flash writes/erases) are
 * kept in a file in SAVE_DIR named after the CRT data: "<hash>-<name>.sav",
 * hash: 8 hex digits of the FNV-1a of the CRT data, name: the CRT file name
 * without the extension, only to recognize it. The same cartridge finds its
 * save file wherever it is started from (any directory, a different name,
 * sent by an external controller), and two cartridges with the same name
 * do not share it. It holds the 8K chunks (bank, ROML/ROMH) that differ from
 * the CRT, so the CRT itself is never modified and deleting the .sav restores
 * the original cartridge.
 *
 * Save files of the older versions, next to the CRT ("<name>.crt" ->
 * "<name>.sav"), are moved to SAVE_DIR when the CRT is started.
 *
 *   SAVE_HEADER, then for every chunk: SAVE_RECORD + 8K of data
 *
 * The save file is applied when the CRT is started, if its header matches the
 * CRT (data size and hash). It is written SAVE_DELAY_US after the last EAPI
 * write (the cartridge keeps running), or before another cartridge is started.
 * It is written to a temporary file first and then renamed.
 */
#define SAVE_MAGIC        "GC64SAV"
#define SAVE_VERSION      1
#define SAVE_DELAY_US     (1000 * 1000)
#define SAVE_EXT          ".sav"
#define SAVE_TMP_EXT      ".tmp"
#define SAVE_DIR          "/SAVES"
#define SAVE_NAME_MAX     64          // bytes of the CRT name in the file name

#pragma pack(push)
#pragma pack(1)
typedef struct {
   char magic[8];          // SAVE_MAGIC
   uint16_t version;       // SAVE_VERSION
   uint16_t chunks;        // number of records
   uint32_t crt_size;      // CRT data size (chips)
   uint32_t crt_hash;      // FNV-1a of the CRT data (packed 8K chunks)
} SAVE_HEADER;

typedef struct {
   uint8_t bank;           // EasyFlash bank (0-63)
   uint8_t romh;           // 0: ROML, 1: ROMH
   uint16_t reserved;
} SAVE_RECORD;
#pragma pack(pop)

// save file path; also the GMod2 EEPROM file path (eep_path): EasyFlash and
// GMod2 never run at the same time
static char save_path[256 + 64];                  // "" = no save file
static const uint8_t *eep_data;                   // GMod2 EEPROM, NULL = not running
static uint32_t save_crt_size;
static uint32_t save_crt_hash;
static uint8_t save_modified[EF_BANKS * 2 / 8];   // chunks different from the CRT
static bool save_pending;                         // changes not written yet
static uint64_t save_last_change;

// file I/O of the chunks in pieces (the chunks may be in the PSRAM)
#define SAVE_PIECE        256
static uint8_t save_piece[SAVE_PIECE];

static inline bool save_is_modified(uint8_t bank, bool romh) {
   uint8_t n = bank * 2 + romh;
   return save_modified[n >> 3] & (1 << (n & 7));
}

// FNV-1a 32 bit
uint32_t ef_save_hash(const uint8_t *data, uint32_t len) {
   uint32_t h = 2166136261u;
   while (len--) {
      h ^= *data++;
      h *= 16777619u;
   }
   return h;
}

// "<dir>/<name>.crt" -> "<dir>/<name><ext>" in out (absolute: the directory
// may change); false (out = "") if it does not fit in max bytes. The save
// file of the older versions
static bool make_path(char *out, size_t max, const char *file_name, const char *ext) {

   out[0] = 0;
   max -= strlen(ext) + sizeof(SAVE_TMP_EXT);

   if (file_name[0] == '/' || strchr(file_name, ':')) {
      if (strlen(file_name) >= max)
         return false;
      strcpy(out, file_name);
   } else {
      if (!dir_current(out, max))
         return false;
      size_t len = strlen(out);
      if (len + 1 + strlen(file_name) >= max) {
         out[0] = 0;
         return false;
      }
      if (len && out[len - 1] != '/')
         strcat(out, "/");
      strcat(out, file_name);
   }

   // replace the extension
   char *slash = strrchr(out, '/');
   char *dot = strrchr(out, '.');
   if (dot && (!slash || dot > slash))
      *dot = 0;
   strcat(out, ext);
   return true;
}

// save file of the CRT data with that hash in out (max bytes): the existing
// one in SAVE_DIR ("<hash>-*<ext>", true), or else the name of a new one,
// with the CRT file name (false)
static bool keyed_path(char *out, size_t max, const char *file_name, uint32_t hash, const char *ext) {

   char pattern[8 + 2 + 8];
   snprintf(pattern, sizeof(pattern), "%08lX-*%s", (unsigned long)hash, ext);

   DIR dir;
   FILINFO info;
   bool found = false;
   if (f_findfirst(&dir, &info, SAVE_DIR, pattern) == FR_OK) {
      found = info.fname[0] != 0;
      f_closedir(&dir);
   }
   if (found && strlen(SAVE_DIR) + 1 + strlen(info.fname) < max) {
      snprintf(out, max, SAVE_DIR "/%s", info.fname);
      return true;
   }

   // new file: "<hash>-<CRT file name without directory and extension><ext>"
   const char *base = strrchr(file_name, '/');
   base = base ? base + 1 : file_name;
   const char *colon = strchr(base, ':');
   if (colon)
      base = colon + 1;
   size_t len = strlen(base);
   const char *dot = strrchr(base, '.');
   if (dot && dot != base)
      len = dot - base;
   if (len > SAVE_NAME_MAX)
      len = SAVE_NAME_MAX;
   snprintf(out, max, SAVE_DIR "/%08lX-%.*s%s", (unsigned long)hash, (int)len, base, ext);
   return false;
}

static bool file_exists(const char *path) {
   FILINFO info;
   return f_stat(path, &info) == FR_OK;
}

// move a save file of the older versions to its place in SAVE_DIR (path):
// false if it stays where it is
static bool move_old_save(const char *old_path, const char *path) {
   FRESULT res = f_mkdir(SAVE_DIR);
   if (res == FR_OK || res == FR_EXIST)
      res = f_rename(old_path, path);
   if (res == FR_OK)
      printf("save file moved to %s\n", path);
   else
      printf("W: cannot move %s to %s (%d)\n", old_path, path, res);
   return res == FR_OK;
}

// save file of a cartridge just loaded (save_path), "" = not saved. old_path
// (max bytes): the save file of the older versions next to the CRT, if it
// exists and there is none in SAVE_DIR, otherwise ""
static void set_save_path(const char *file_name, uint32_t hash, const char *ext,
                          char *old_path, size_t max) {
   old_path[0] = 0;
   if (!file_name) {
      save_path[0] = 0;
      return;
   }
   if (keyed_path(save_path, sizeof(save_path), file_name, hash, ext))
      return;
   if (make_path(old_path, max, file_name, ext) && !file_exists(old_path))
      old_path[0] = 0;
}

// apply the save file to the cartridge data (before core1 starts): true if
// it is for this cartridge
static bool save_load(const char *path) {

   FIL file;
   if (!file_open(&file, path, FA_READ))
      return false;     // no save file yet

   SAVE_HEADER h;
   bool ok = file_read(&file, &h, sizeof(h)) == sizeof(h) &&
             memcmp(h.magic, SAVE_MAGIC, sizeof(h.magic)) == 0 &&
             h.version == SAVE_VERSION;

   if (ok && (h.crt_size != save_crt_size || h.crt_hash != save_crt_hash)) {
      printf("W: %s is for another cartridge, ignored\n", path);
      file_close(&file);
      return false;
   }

   uint16_t n = 0;
   for (; ok && n < h.chunks; n++) {
      SAVE_RECORD r;
      ok = file_read(&file, &r, sizeof(r)) == sizeof(r) && r.bank < EF_BANKS;
      for (uint32_t ofs = 0; ok && ofs < EF_CHUNK_SIZE; ofs += SAVE_PIECE)
         ok = file_read(&file, save_piece, SAVE_PIECE) == SAVE_PIECE &&
              ef_chunk_write(r.bank, r.romh, ofs, save_piece, SAVE_PIECE);
      if (ok) {
         uint8_t i = r.bank * 2 + (r.romh ? 1 : 0);
         save_modified[i >> 3] |= 1 << (i & 7);
      }
   }

   file_close(&file);

   if (ok)
      printf("EasyFlash: %d chunks loaded from %s\n", n, path);
   else
      printf("E: %s not valid\n", path);
   return ok;
}

// SAVE_DIR for a new save file
static bool make_save_dir(const char *path) {
   if (strncmp(path, SAVE_DIR "/", strlen(SAVE_DIR) + 1) != 0)
      return true;
   FRESULT res = f_mkdir(SAVE_DIR);
   return res == FR_OK || res == FR_EXIST;
}

// a chunk was changed by the cartridge
void ef_save_mark(uint8_t bank, bool romh) {
   uint8_t i = bank * 2 + (romh ? 1 : 0);
   save_modified[i >> 3] |= 1 << (i & 7);
   save_pending = true;
   save_last_change = time_us_64();
}

static bool save_write_rec(FIL *file, uint8_t bank, bool romh) {
   SAVE_RECORD r = { bank, (uint8_t)(romh ? 1 : 0), 0 };
   bool ok = file_write(file, &r, sizeof(r)) == sizeof(r);
   for (uint32_t ofs = 0; ok && ofs < EF_CHUNK_SIZE; ofs += SAVE_PIECE)
      ok = ef_chunk_read(bank, romh, ofs, save_piece, SAVE_PIECE) &&
           file_write(file, save_piece, SAVE_PIECE) == SAVE_PIECE;
   return ok;
}

// write all the changed chunks (core1 keeps running: it only reads them)
void ef_save_flush(void) {

   save_pending = false;
   if (!save_path[0])
      return;

   char tmp_path[sizeof(save_path)];
   strcpy(tmp_path, save_path);
   strcat(tmp_path, SAVE_TMP_EXT);

   SAVE_HEADER h;
   memcpy(h.magic, SAVE_MAGIC, sizeof(h.magic));
   h.version = SAVE_VERSION;
   h.chunks = 0;
   h.crt_size = save_crt_size;
   h.crt_hash = save_crt_hash;
   for (uint8_t bank = 0; bank < EF_BANKS; bank++)
      h.chunks += save_is_modified(bank, false) + save_is_modified(bank, true);

   FIL file;
   bool ok = make_save_dir(save_path) &&
             file_open(&file, tmp_path, FA_WRITE | FA_CREATE_ALWAYS) &&
             file_write(&file, &h, sizeof(h)) == sizeof(h);

   for (uint8_t bank = 0; ok && bank < EF_BANKS; bank++) {
      for (uint8_t romh = 0; ok && romh < 2; romh++) {
         if (save_is_modified(bank, romh))
            ok = save_write_rec(&file, bank, romh);
      }
   }

   ok = file_close(&file) && ok;

   // replace the old save file
   if (ok) {
      f_unlink(save_path);
      ok = f_rename(tmp_path, save_path) == FR_OK;
   }

   if (ok)
      printf("EasyFlash: %d chunks saved to %s\n", h.chunks, save_path);
   else
      printf("E: failed to write %s\n", save_path);
}

// write a pending save and forget the current save file
void ef_save_stop(void) {
   if (save_pending)
      ef_save_flush();
   if (!eep_data)            // the path is the GMod2 EEPROM one (gmod2_eep_stop)
      save_path[0] = 0;
   save_pending = false;
   memset(save_modified, 0, sizeof(save_modified));
}

// set up the save file of an EasyFlash cartridge just loaded
void ef_save_start(const char *file_name, uint32_t crt_size, uint32_t crt_hash) {
   save_crt_size = crt_size;
   save_crt_hash = crt_hash;

   char old_path[sizeof(save_path)];
   set_save_path(file_name, crt_hash, SAVE_EXT, old_path, sizeof(old_path));
   if (!save_path[0]) {
      printf("W: EasyFlash changes will not be saved\n");
      return;
   }

   if (!old_path[0]) {
      save_load(save_path);
   } else if (save_load(old_path)) {
      // older save file of this cartridge: moved, or used where it is
      if (!move_old_save(old_path, save_path))
         strcpy(save_path, old_path);
   }
}

// the cartridge stopped writing: time to write the save file
bool ef_save_due(void) {
   return save_pending && time_us_64() - save_last_change > SAVE_DELAY_US;
}

/*
 * GMod2 EEPROM file "<hash>-<name>.eep" in SAVE_DIR, as the EasyFlash save
 * file (hash of the CRT data; one of the older versions next to the CRT,
 * "<name>.eep", is moved there): the 2K of the 93C86 EEPROM, raw (word n:
 * byte 2n high, 2n + 1 low). Loaded when the CRT is started (erased if
 * missing), written EEP_DELAY_US after the last EEPROM write (the cartridge
 * keeps running), or when the cartridge is stopped.
 */
#define EEP_EXT           ".eep"
#define EEP_DELAY_US      (1000 * 1000)

#define eep_path    save_path                     // "" = not saved
static uint32_t eep_size;
static uint32_t eep_seen;                         // changes counter seen
static bool eep_pending;
static uint64_t eep_last_change;

// read the EEPROM file: true if valid
static bool eep_load(const char *path, uint8_t *data, uint32_t size) {
   FIL file;
   if (!file_open(&file, path, FA_READ))
      return false;     // no EEPROM file yet
   bool ok = file_read(&file, data, size) == size;
   file_close(&file);
   if (ok) {
      printf("GMod2: EEPROM loaded from %s\n", path);
   } else {
      memset(data, 0xFF, size);
      printf("E: %s not valid\n", path);
   }
   return ok;
}

void gmod2_eep_start(const char *file_name, uint32_t crt_hash, uint8_t *data, uint32_t size) {

   eep_data = data;
   eep_size = size;
   eep_pending = false;
   eep_seen = 0;
   memset(data, 0xFF, size);

   char old_path[sizeof(eep_path)];
   set_save_path(file_name, crt_hash, EEP_EXT, old_path, sizeof(old_path));
   if (!eep_path[0]) {
      printf("W: GMod2 EEPROM changes will not be saved\n");
      return;
   }

   if (!old_path[0]) {
      eep_load(eep_path, data, size);
   } else if (eep_load(old_path, data, size)) {
      if (!move_old_save(old_path, eep_path))
         strcpy(eep_path, old_path);
   }
}

static void eep_flush(void) {

   eep_pending = false;
   if (!eep_path[0] || !eep_data)
      return;

   char tmp_path[sizeof(eep_path)];
   strcpy(tmp_path, eep_path);
   strcat(tmp_path, SAVE_TMP_EXT);

   FIL file;
   bool ok = make_save_dir(eep_path) &&
             file_open(&file, tmp_path, FA_WRITE | FA_CREATE_ALWAYS) &&
             file_write(&file, (void *)eep_data, eep_size) == eep_size;
   ok = file_close(&file) && ok;
   if (ok) {
      f_unlink(eep_path);
      ok = f_rename(tmp_path, eep_path) == FR_OK;
   }

   if (ok)
      printf("GMod2: EEPROM saved to %s\n", eep_path);
   else
      printf("E: failed to write %s\n", eep_path);
}

void gmod2_eep_poll(uint32_t changes) {
   if (!eep_data)
      return;
   if (changes != eep_seen) {
      eep_seen = changes;
      eep_pending = true;
      eep_last_change = time_us_64();
   } else if (eep_pending && time_us_64() - eep_last_change > EEP_DELAY_US) {
      eep_flush();
   }
}

void gmod2_eep_stop(uint32_t changes) {
   if (eep_data && (eep_pending || changes != eep_seen))
      eep_flush();
   eep_data = NULL;
   eep_path[0] = 0;
   eep_pending = false;
}
