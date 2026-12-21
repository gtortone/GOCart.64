#ifndef EXT_LINK_H
#define EXT_LINK_H

/*
 * Link protocol with an external controller (docs/spi_protocol.md): a CRT file
 * is received in frames, stored on the SD card and started.
 *
 * No dependency on the hardware: the frames are exchanged by ext_spi.cpp
 */

#include <cstdint>

#define EXT_REQUEST_SIZE      528
#define EXT_RESPONSE_SIZE     64

// received files (the directory is created if missing)
#define EXT_DIR               "/REMOTE"
#define EXT_TMP_FILE          EXT_DIR "/TRANSFER.TMP"

typedef enum {
   EXT_NONE = 0,     // nothing to do
   EXT_UPDATED,      // the response has changed
   EXT_STARTED,      // cartridge started, or launcher started again on error
} EXT_EVENT;

// process a request of EXT_REQUEST_SIZE bytes, false if it was dropped
bool ext_link_request(const uint8_t *frame);

// build the response (EXT_RESPONSE_SIZE bytes)
void ext_link_response(uint8_t *frame);

// slow operations: write of the blocks received, start of the cartridge. To be
// called when the next request can already be received. Timeout of the transfer
EXT_EVENT ext_link_poll(void);

#endif
