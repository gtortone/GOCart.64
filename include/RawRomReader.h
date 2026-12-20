
#ifndef RAWROMREADER_H
#define RAWROMREADER_H

#include <cstdint>
#include <cstring>

#include "Reader.h"

#define RAW_BANK_SIZE      (8 * 1024)
#define RAW_ROM_MIN_SIZE   (16 * 1024)
#define RAW_ROM_MAX_SIZE   (1024 * 1024)

/*
 * class RawRomReader
 * Raw image (.BIN/.ROM, no CRT header) of a cartridge with 8K banks, read as
 * if it was a CRT file: the CRT and chip headers are generated on the fly, so
 * the image is loaded by CRTParser/run_cart() like any other cartridge.
 *
 * A raw image does not tell the cartridge type: detect() guesses it from the
 * bank with the "CBM80" identifier, that is the one selected at reset:
 *  - first bank: Magic Desk (19), 24K-1M, any number of banks (an image can
 *    end at the last bank used)
 *  - last bank: Hucky (57, subtype 1), 16K, 32K or 64K: the bank bits are
 *    inverted
 * This bank must also have a write to the bank register ($DE00). RGCD images
 * (57, subtype 0) look like Magic Desk ones and are not detected.
 */
class RawRomReader : public IDataReader {

public:
   RawRomReader(IDataReader &r) : r(r) {}

   // false: not a supported image (or 8K/16K/Ultimax cartridge, see run_rom)
   // (noinline: its buffers are not on the stack while the image is loaded)
   bool __attribute__((noinline)) detect(void) {

      type = 0;
      pos = 0;
      uint32_t len = r.size();
      if (len < RAW_ROM_MIN_SIZE || len > RAW_ROM_MAX_SIZE || len % RAW_BANK_SIZE)
         return false;
      banks = len / RAW_BANK_SIZE;

      uint32_t boot_bank;
      if (has_cbm80(0)) {
         if (len <= 16*1024)
            return false;        // normal 16K cartridge
         boot_bank = 0;
         type = 19;
         subtype = 0;
      } else if (len <= 64*1024 && !(len & (len - 1)) && has_cbm80(banks - 1)) {
         boot_bank = banks - 1;
         type = 57;
         subtype = 1;
      } else {
         return false;
      }

      if (!writes_bank_register(boot_bank) || !seek(0)) {
         type = 0;
         return false;
      }
      return true;
   }

   const char *type_name(void) const {
      return type == 19 ? "Magic Desk" : (type == 57 ? "Hucky" : "unknown");
   }

   bool read(uint8_t *dst, size_t n) override {

      if (!type || n > size() - pos)
         return false;

      while (n) {
         size_t k;
         if (pos < CRT_HDR) {
            uint8_t header[CRT_HDR];
            crt_header(header);
            k = min_size(n, CRT_HDR - pos);
            memcpy(dst, header + pos, k);
         } else {
            uint32_t bank = (pos - CRT_HDR) / PACKET;
            uint32_t ofs = (pos - CRT_HDR) % PACKET;
            if (ofs < CHIP_HDR) {
               uint8_t header[CHIP_HDR];
               chip_header(header, bank);
               k = min_size(n, CHIP_HDR - ofs);
               memcpy(dst, header + ofs, k);
            } else {
               // the raw data is always read in order
               k = min_size(n, PACKET - ofs);
               if (!r.read(dst, k))
                  return false;
            }
         }
         dst += k;
         pos += k;
         n -= k;
      }
      return true;
   }

   bool seek(size_t new_pos) override {

      if (new_pos > size())
         return false;

      // position in the raw image: the headers are skipped
      uint32_t raw = 0;
      if (new_pos > CRT_HDR) {
         uint32_t ofs = (new_pos - CRT_HDR) % PACKET;
         raw = (new_pos - CRT_HDR) / PACKET * RAW_BANK_SIZE + (ofs > CHIP_HDR ? ofs - CHIP_HDR : 0);
      }
      if (!r.seek(raw))
         return false;
      pos = new_pos;
      return true;
   }

   size_t tell() const override { return pos; }
   bool eof() const override { return pos >= size(); }
   size_t size() const override { return type ? CRT_HDR + banks * PACKET : 0; }

private:
   static constexpr uint32_t CRT_HDR = 64;
   static constexpr uint32_t CHIP_HDR = 16;
   static constexpr uint32_t PACKET = CHIP_HDR + RAW_BANK_SIZE;

   IDataReader &r;
   uint16_t type = 0;         // CRT hardware type, 0: not detected
   uint8_t subtype = 0;
   uint32_t banks = 0;
   uint32_t pos = 0;          // position in the generated CRT

   static size_t min_size(size_t a, size_t b) { return a < b ? a : b; }

   // "CBM80" (PETSCII) at $8004
   bool has_cbm80(uint32_t bank) {
      uint8_t id[5];
      return r.seek(bank * RAW_BANK_SIZE + 4) && r.read(id, sizeof(id)) &&
             memcmp(id, "\xc3\xc2\xcd" "80", sizeof(id)) == 0;
   }

   // look for STA/STX/STY $DE00 or STA $DE00,X / $DE00,Y
   bool writes_bank_register(uint32_t bank) {

      if (!r.seek(bank * RAW_BANK_SIZE))
         return false;

      uint8_t op = 0, lo = 0;    // previous two bytes
      uint8_t buf[64];
      for (uint32_t ofs = 0; ofs < RAW_BANK_SIZE; ofs += sizeof(buf)) {
         if (!r.read(buf, sizeof(buf)))
            return false;
         for (uint32_t i = 0; i < sizeof(buf); i++) {
            if (buf[i] == 0xDE && lo == 0x00 &&
                (op == 0x8D || op == 0x8E || op == 0x8C || op == 0x9D || op == 0x99))
               return true;
            op = lo;
            lo = buf[i];
         }
      }
      return false;
   }

   void crt_header(uint8_t *h) const {
      memset(h, 0, CRT_HDR);
      memcpy(h, "C64 CARTRIDGE   ", 16);
      h[0x13] = CRT_HDR;         // header length
      h[0x14] = 0x01;            // version 1.1 (hardware subtype)
      h[0x15] = 0x01;
      h[0x17] = type;
      h[0x18] = 0;               // EXROM
      h[0x19] = 1;               // GAME: 8K mode
      h[0x1A] = subtype;
      memcpy(h + 0x20, "RAW IMAGE", 9);
   }

   void chip_header(uint8_t *h, uint32_t bank) const {
      memset(h, 0, CHIP_HDR);
      memcpy(h, "CHIP", 4);
      h[0x06] = PACKET >> 8;     // packet length
      h[0x07] = PACKET & 0xFF;
      h[0x0B] = bank;            // up to 128 banks
      h[0x0C] = 0x80;            // load address $8000
      h[0x0E] = RAW_BANK_SIZE >> 8;
   }
};

#endif
