/*
 * Link protocol with an external controller, see docs/spi_protocol.md
 *
 * Everything runs on core0, called by ext_spi_poll()
 */
#include <stdio.h>
#include <cstring>
#include "pico/stdlib.h"

#include "ff.h"
#include "filesystem.h"
#include "cartridge.h"
#include "menu_sd.h"
#include "psram.h"
#include "Reader.h"
#include "BufferReader.h"
#include "ext_link.h"

#define PROTOCOL_VERSION      1

#define REQUEST_MAGIC         0x47
#define RESPONSE_MAGIC        0x67

#define PAYLOAD_OFFSET        12
#define PAYLOAD_SIZE          512
#define REQUEST_CRC_OFFSET    (PAYLOAD_OFFSET + PAYLOAD_SIZE)
#define RESPONSE_CRC_OFFSET   60

static_assert(REQUEST_CRC_OFFSET + 4 == EXT_REQUEST_SIZE, "request layout");
static_assert(RESPONSE_CRC_OFFSET + 4 == EXT_RESPONSE_SIZE, "response layout");

// 2 MB (Magic Desk 16) and the CRT headers
#define MAX_FILE_SIZE         0x210000u

#define NAME_MAX_BYTES        127      // without the terminator
#define BEGIN_NAME_OFFSET     8

#define BEGIN_FLAG_START      0x01
#define BEGIN_FLAG_STORE      0x02     // stored on the SD card also with the PSRAM

#define RESPONSE_FLAG_PSRAM   0x0001
#define RESPONSE_FLAG_SD      0x0002
#define RESPONSE_FLAG_IN_PSRAM 0x0004   // the file of the session is in the PSRAM

#define TRANSFER_TIMEOUT_US   10000000
#define START_DELAY_US        500000   // max wait for the master to read STARTING

// blocks collected in RAM and written on the SD card together: a write of more
// sectors takes little more than one of a single sector
#define WRITE_BLOCKS          4

// A file to start is received in the PSRAM, if there is one, above the
// cartridge images (EF_PSRAM_MAX) and the REU memory: the SD card is not used
#define PSRAM_FILE_OFFSET     0x400000u
#define PSRAM_FILE            PSRAM_UNCACHED(PSRAM_FILE_OFFSET)

#define CRT_SIGNATURE         "C64 CARTRIDGE   "
#define CRT_SIGNATURE_LEN     16

enum {
   CMD_EXT_STATUS = 0x01,
   CMD_EXT_BEGIN  = 0x10,
   CMD_EXT_DATA   = 0x11,
   CMD_EXT_END    = 0x12,
   CMD_EXT_ABORT  = 0x13,
};

enum {
   ST_IDLE = 0,
   ST_RECEIVING,
   ST_STORED,
   ST_STARTING,
   ST_RUNNING,
   ST_ERROR,
};

enum {
   ERR_NONE = 0,
   ERR_COMMAND,
   ERR_VERSION,
   ERR_NAME,
   ERR_SIZE,
   ERR_NOT_CRT,
   ERR_SD,
   ERR_SD_FULL,
   ERR_FILE_CRC,
   ERR_START,
   ERR_SESSION,
   ERR_TIMEOUT,
};

// protocol state, reported in every response
static uint8_t state = ST_IDLE;
static uint8_t error = ERR_NONE;
static uint16_t ack_seq;
static uint16_t session;
static uint32_t next_offset;

// transfer in progress. Static: a file object is too large for the core0 stack
static FIL file;
static bool file_is_open;
static char path[sizeof(EXT_DIR) + 1 + NAME_MAX_BYTES];
static uint32_t declared_size;         // 0: not known
static uint32_t file_crc;
static bool last_block;                // a block shorter than 512 was received
static bool start_requested;
static bool in_psram;                  // received in the PSRAM, not on the SD card
static uint32_t file_size;             // size of the complete file

// blocks received (next_offset includes them) and not written yet
static uint8_t write_buf[WRITE_BLOCKS * PAYLOAD_SIZE] __attribute__((aligned(4)));
static uint32_t write_len;

static uint32_t begin_time;
static uint32_t request_time;          // last valid request
static uint32_t start_time;            // end of the transfer (ST_STARTING)
static bool start_now;                 // the master has read ST_STARTING

//
// CRC-32 (zlib), 4 bits at a time: small table
//

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t len) {

   static const uint32_t table[16] = {
      0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC,
      0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
      0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
      0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
   };

   crc = ~crc;
   while (len--) {
      crc ^= *data++;
      crc = (crc >> 4) ^ table[crc & 0x0F];
      crc = (crc >> 4) ^ table[crc & 0x0F];
   }
   return ~crc;
}

//
// little endian fields
//

static uint16_t get16(const uint8_t *p) {
   return p[0] | (p[1] << 8);
}

static uint32_t get32(const uint8_t *p) {
   return get16(p) | ((uint32_t)get16(p + 2) << 16);
}

static void put16(uint8_t *p, uint16_t v) {
   p[0] = v & 0xFF;
   p[1] = v >> 8;
}

static void put32(uint8_t *p, uint32_t v) {
   put16(p, v & 0xFFFF);
   put16(p + 2, v >> 16);
}

//
// transfer
//

// After an SD error the file cannot be closed and FatFs keeps it locked: it
// stays open here and is closed by the next call
static FRESULT close_file(void) {
   FRESULT res = f_close(&file);
   // FR_INVALID_OBJECT: the card has been mounted again, nothing to close
   file_is_open = res != FR_OK && res != FR_INVALID_OBJECT;
   return res;
}

static void discard_file(void) {
   write_len = 0;
   in_psram = false;
   if (!file_is_open)
      return;
   close_file();
   if (!file_is_open)
      f_unlink(EXT_TMP_FILE);
}

static void fail(uint8_t code) {
   printf("ext: transfer failed, error %u at %lu\n", code, (unsigned long)next_offset);
   discard_file();
   state = ST_ERROR;
   error = code;
}

// write the collected blocks, on error the transfer fails
static bool flush_blocks(void) {

   if (!write_len)
      return true;

   UINT written;
   FRESULT res = f_write(&file, write_buf, write_len, &written);
   if (res != FR_OK) {
      printf("ext: SD error %d\n", res);
      fail(ERR_SD);
      return false;
   }
   if (written != write_len) {
      fail(ERR_SD_FULL);
      return false;
   }
   write_len = 0;
   return true;
}

// no directory, no characters refused by FAT, ".crt" extension
static bool name_valid(const char *name, uint32_t len) {

   if (len < 5 || len > NAME_MAX_BYTES || name[0] == '.')
      return false;

   for (uint32_t i = 0; i < len; i++) {
      uint8_t c = name[i];
      if (c < 0x20 || c == 0x7F || strchr("/\\:*?\"<>|", c))
         return false;
   }

   const char *ext = name + len - 4;
   return ext[0] == '.' && (ext[1] | 0x20) == 'c' && (ext[2] | 0x20) == 'r' && (ext[3] | 0x20) == 't';
}

static void cmd_begin(uint16_t new_session, const uint8_t *payload, uint32_t len) {

   if (new_session == 0) {
      if (state != ST_ERROR)
         error = ERR_COMMAND;
      return;
   }
   if (new_session == session)
      return;        // repetition

   // the session is opened in any case: the master finds the error in it
   discard_file();
   session = new_session;
   state = ST_RECEIVING;
   error = ERR_NONE;
   next_offset = 0;
   file_crc = 0;
   last_block = false;
   start_now = false;
   begin_time = time_us_32();

   if (len <= BEGIN_NAME_OFFSET)
      return fail(ERR_COMMAND);
   if (payload[0] != PROTOCOL_VERSION)
      return fail(ERR_VERSION);

   start_requested = payload[1] & BEGIN_FLAG_START;
   bool store = payload[1] & BEGIN_FLAG_STORE;
   declared_size = get32(payload + 4);

   const char *name = (const char *)payload + BEGIN_NAME_OFFSET;
   uint32_t name_len = strnlen(name, len - BEGIN_NAME_OFFSET);
   if (name_len == len - BEGIN_NAME_OFFSET || !name_valid(name, name_len))
      return fail(ERR_NAME);
   if (declared_size > MAX_FILE_SIZE)
      return fail(ERR_SIZE);
   if (file_is_open)
      return fail(ERR_SD);    // file of the previous transfer still not closed

   strcpy(path, EXT_DIR "/");
   strcat(path, name);

   // a file to start without a copy on the SD card: in the PSRAM
   if (start_requested && !store && psram_size() >= PSRAM_FILE_OFFSET + MAX_FILE_SIZE) {
      in_psram = true;
      printf("\next: receiving %s in the PSRAM (%lu bytes)\n", name, (unsigned long)declared_size);
      return;
   }

   FRESULT res = f_mkdir(EXT_DIR);
   if (res == FR_OK || res == FR_EXIST)
      res = f_open(&file, EXT_TMP_FILE, FA_CREATE_ALWAYS | FA_WRITE);
   if (res != FR_OK) {
      printf("ext: SD error %d\n", res);
      return fail(ERR_SD);
   }
   file_is_open = true;
   printf("\next: receiving %s (%lu bytes)\n", path, (unsigned long)declared_size);
}

static void cmd_data(uint32_t offset, const uint8_t *data, uint32_t len) {

   if (offset != next_offset)
      return;        // repetition, or a previous block is missing
   if (!len || last_block) {
      error = ERR_COMMAND;
      return;
   }

   if (offset == 0 && (len < CRT_SIGNATURE_LEN || memcmp(data, CRT_SIGNATURE, CRT_SIGNATURE_LEN) != 0))
      return fail(ERR_NOT_CRT);
   if (offset + len > (declared_size ? declared_size : MAX_FILE_SIZE))
      return fail(ERR_SIZE);

   if (in_psram) {
      memcpy(PSRAM_FILE + offset, data, len);
   } else {
      // normally already written by ext_link_poll()
      if (write_len + len > sizeof(write_buf) && !flush_blocks())
         return;

      memcpy(write_buf + write_len, data, len);
      write_len += len;
   }

   file_crc = crc32_update(file_crc, data, len);
   next_offset += len;
   last_block = len < PAYLOAD_SIZE;
}

static void cmd_end(const uint8_t *payload, uint32_t len) {

   if (len < 8) {
      error = ERR_COMMAND;
      return;
   }

   uint32_t size = get32(payload);
   if (size > next_offset)
      return;        // data missing: the master continues from next_offset
   if (size != next_offset || size == 0 || (declared_size && size != declared_size))
      return fail(ERR_SIZE);
   if (get32(payload + 4) != file_crc)
      return fail(ERR_FILE_CRC);

   if (in_psram) {
      // the data read back from the PSRAM (write_buf is free)
      uint32_t crc = 0;
      for (uint32_t pos = 0; pos < size; pos += sizeof(write_buf)) {
         uint32_t n = size - pos < sizeof(write_buf) ? size - pos : sizeof(write_buf);
         memcpy(write_buf, PSRAM_FILE + pos, n);
         crc = crc32_update(crc, write_buf, n);
      }
      if (crc != file_crc) {
         printf("ext: PSRAM data differs\n");
         return fail(ERR_FILE_CRC);
      }
      printf("ext: %lu bytes received in the PSRAM in %lu ms\n", (unsigned long)size,
             (unsigned long)((time_us_32() - begin_time) / 1000));
      file_size = size;
      state = ST_STARTING;
      start_time = time_us_32();
      return;
   }

   if (!flush_blocks())
      return;

   // final name: an existing file is replaced only now
   FRESULT res = close_file();
   if (res == FR_OK) {
      res = f_unlink(path);
      if (res == FR_OK || res == FR_NO_FILE)
         res = f_rename(EXT_TMP_FILE, path);
   }
   if (res != FR_OK) {
      printf("ext: SD error %d\n", res);
      if (!file_is_open)
         f_unlink(EXT_TMP_FILE);
      return fail(ERR_SD);
   }

   printf("ext: %lu bytes stored in %lu ms\n", (unsigned long)size,
          (unsigned long)((time_us_32() - begin_time) / 1000));
   state = start_requested ? ST_STARTING : ST_STORED;
   start_time = time_us_32();
}

bool ext_link_request(const uint8_t *frame) {

   if (frame[0] != REQUEST_MAGIC ||
       get32(frame + REQUEST_CRC_OFFSET) != crc32_update(0, frame, REQUEST_CRC_OFFSET))
      return false;

   const uint8_t cmd = frame[1];
   const uint32_t len = get16(frame + 8);
   const uint16_t req_session = get16(frame + 10);
   const uint8_t *payload = frame + PAYLOAD_OFFSET;

   ack_seq = get16(frame + 2);
   request_time = time_us_32();
   if (state != ST_ERROR)
      error = ERR_NONE;

   // this request was exchanged with a response that contained ST_STARTING
   if (state == ST_STARTING)
      start_now = true;

   if (cmd == CMD_EXT_STATUS)
      return true;

   bool known = cmd == CMD_EXT_BEGIN || cmd == CMD_EXT_DATA || cmd == CMD_EXT_END || cmd == CMD_EXT_ABORT;
   if (!known || len > PAYLOAD_SIZE) {
      if (state != ST_ERROR)
         error = ERR_COMMAND;
      return true;
   }

   if (cmd == CMD_EXT_BEGIN) {
      cmd_begin(req_session, payload, len);
      return true;
   }

   if (req_session != session) {
      if (state != ST_ERROR)
         error = ERR_SESSION;
      return true;
   }
   if (state != ST_RECEIVING)
      return true;   // repetition

   if (cmd == CMD_EXT_DATA) {
      cmd_data(get32(frame + 4), payload, len);
   } else if (cmd == CMD_EXT_END) {
      cmd_end(payload, len);
   } else {
      printf("ext: transfer aborted\n");
      discard_file();
      state = ST_IDLE;
   }
   return true;
}

void ext_link_response(uint8_t *frame) {

   uint16_t flags = 0;
   if (psram_size())
      flags |= RESPONSE_FLAG_PSRAM;
   if (filesystem_mounted())
      flags |= RESPONSE_FLAG_SD;
   if (in_psram)
      flags |= RESPONSE_FLAG_IN_PSRAM;

   memset(frame, 0, EXT_RESPONSE_SIZE);
   frame[0] = RESPONSE_MAGIC;
   frame[1] = PROTOCOL_VERSION;
   put16(frame + 2, ack_seq);
   put32(frame + 4, next_offset);
   put16(frame + 8, session);
   frame[10] = state;
   frame[11] = error;
   put16(frame + 12, flags);
   put32(frame + 14, MAX_FILE_SIZE);
   put32(frame + RESPONSE_CRC_OFFSET, crc32_update(0, frame, RESPONSE_CRC_OFFSET));
}

// start the CRT received in the PSRAM. The CRT is not on the SD card, but its
// path gives the save files "<name>.sav" (EasyFlash) and "<name>.eep" (GMod2)
// in EXT_DIR: they are found again when the same cartridge is sent again
// (checked with the CRT data). Without the SD card the changes are not saved
static bool __attribute__((noinline)) ext_run_psram(void) {
   const char *save_name = NULL;
   if (filesystem_mounted()) {
      FRESULT res = f_mkdir(EXT_DIR);
      if (res == FR_OK || res == FR_EXIST)
         save_name = path;
      else
         printf("ext: SD error %d, changes not saved\n", res);
   }
   BufferReader br(PSRAM_FILE, file_size);
   return run_cart(br, save_name) == 0;
}

EXT_EVENT ext_link_poll(void) {

   if (state == ST_RECEIVING && !in_psram && write_len == sizeof(write_buf) && !flush_blocks())
      return EXT_UPDATED;

   if (state == ST_RECEIVING && time_us_32() - request_time > TRANSFER_TIMEOUT_US) {
      fail(ERR_TIMEOUT);
      return EXT_UPDATED;
   }

   if (state == ST_STARTING && (start_now || time_us_32() - start_time > START_DELAY_US)) {
      start_now = false;
      if (in_psram ? ext_run_psram() : sd_run_crt(path)) {
         state = ST_RUNNING;
      } else {
         printf("ext: cartridge not started\n");
         state = ST_ERROR;
         error = ERR_START;
         run_launcher();      // back to the menu
      }
      return EXT_STARTED;
   }

   return EXT_NONE;
}
