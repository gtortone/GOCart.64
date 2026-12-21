#ifndef EXT_SPI_H
#define EXT_SPI_H

/*
 * SPI slave on the EXT header (SPI1, GPIO 40-43) for an external controller:
 * see docs/spi_protocol.md. Always in the release builds, in the debug ones
 * with -DEXT_SPI=ON (the debug UART uses the same pins).
 */

#ifdef EXT_SPI

void ext_spi_init(void);

// core0, often, never while a file operation is in progress: serves one frame
// at most. True if the running cartridge has been replaced (by the received
// one, or by the launcher if it cannot be started)
bool ext_spi_poll(void);

#else

static inline void ext_spi_init(void) {}
static inline bool ext_spi_poll(void) { return false; }

#endif

#endif
