# GOCart.64

Multicart for the Commodore 64 based on the Raspberry Pi RP2350.

GOCart.64 plugs into the C64 expansion port and emulates many cartridge types
in software: the RP2350 serves every bus cycle of the C64 in real time from
its SRAM. Files are selected from a menu on the C64 screen and loaded from an
SD card. The project started as a port of
[Kung Fu Flash](https://github.com/KimJorgensen/KungFuFlash) to the RP2350
and uses its C64 launcher.

## Features

- Menu on the C64 screen to browse the SD card and start files
- CRT cartridge images: 23 hardware types, including EasyFlash up to 1 MB
  and Magic Desk 16 up to 2 MB
- Raw ROM images (8K, 16K, Ultimax)
- PRG and P00 programs
- Disk and tape images: browse D64/D71/D81 and T64, load the programs
- EasyFlash flash writes (EAPI) kept in a save file in `/SAVES`, found by the CRT data
- GMod2 EEPROM emulated and kept in a file next to the CRT
- REU (RAM expansion, 1 MB with the PSRAM, else 256K) for the programs
- Optional 8 MB QSPI PSRAM for cartridge images larger than the SRAM buffer
- Bus timing calibration cartridge: finds the timing that works on your C64
- Clean start before every launch: VIC-II and SID cleared, C64 RAM filled with the power-on pattern (64 bytes $00, 64 bytes $FF)
- The menu starts from the directory of the last launched file
- Debug shell (USB and UART) with diagnostic tools
- SPI link: an external controller can send a CRT file and start it

## Menu keys

| Key | Action |
|---|---|
| CRSR keys, joystick | Change the selection |
| RETURN, fire | Start the file, open the directory or the image |
| SHIFT+RETURN | File options: REU (PRG, P00), start at power on (CRT, ROM, BIN) |
| HOME | Root directory |
| DEL, fire + left | Parent directory |
| A-Z, fire + up | Search |
| F1, fire + down | Help |
| F5, fire + right | Settings: REU for the programs, clean start, boot command |
| F7 | BASIC with the REU |
| F8 | BASIC, no cartridge and no REU |
| RUN/STOP | Read the SD card again (e.g. after changing it) |

The settings are saved in the configuration file as soon as they are changed.

In the lists the colors tell what a file is, in all the color themes:

| Color | Files |
|---|---|
| Yellow | Directories |
| Light green | PRG, P00, CRT (and the PRG files in a disk or tape image) |
| Cyan | Other files that can be opened or started: D64/D71/D81, T64, ROM/BIN, TXT, UPD |
| Gray | Files that cannot be started |

## Autostart

A CRT, ROM or BIN file can be started at power on, without the menu: select it
with SHIFT+RETURN, then "Start at power on". Only one file at a time: setting
another file replaces it, and RETURN again on the same option turns it off.

- Hold button 1 while the C64 is switched on to turn the autostart off and get
  the menu.
- If the file cannot be started (deleted, renamed, not supported) the menu shows
  a message.
- A reset of the C64 does not start the file again: only a power on does.

### Boot command

Instead of a file, a BASIC command can be typed at power on, for example
`LOAD"PROG",8,1` for a program on a drive (Meatloaf, SD2IEC, 1541...). In F5:

- "Boot command": RETURN edits the command on the top line (38 characters at
  most). RETURN confirms, RUN/STOP keeps the old text, CLR clears the line,
  HOME/DEL/INST and the cursor keys work as usual. An empty command turns it off.
- "RUN after the command": on (default), RUN is typed after the command.
- "Fast LOAD (JiffyDOS)": on (default), see below.

At power on BASIC starts, the command appears on the first input line and is
executed as if typed, followed by `RUN` if that setting is on. The REU follows
the F5 setting, as with F7.

In the menu the letters are shown lowercase (the menu uses the lowercase
character set): they are the normal letters, uppercase on the BASIC screen.
SHIFT + letter gives the graphic characters, as in BASIC.

The boot command and the autostart file exclude each other: setting one clears
the other. Button 1 held at power on turns both off.

#### Fast LOAD

With "Fast LOAD (JiffyDOS)" on, before typing the command GOCart.64 asks the
drive of the command (the number after the file name, `LOAD"PROG",9,1`: 9; 8 if
there is none) whether it knows the JiffyDOS protocol, as Meatloaf, SD2IEC or a
drive with a JiffyDOS ROM do. If it does, a small LOAD routine is copied into
the C64 memory and takes the place of the KERNAL LOAD: the command, and the files
that the program loads later with the KERNAL LOAD, go with JiffyDOS. A drive
without JiffyDOS gets the normal KERNAL LOAD.

The routine comes from the Meatloaf launcher
[mll64](https://github.com/gtortone/meatloaf-launcher) and has the same limits:
it is in $0293-$02A0, $02A7-$02FF and in the cassette buffer ($0334-$03FF). It
checks itself at each LOAD: if a program has overwritten it, as many compressed
games do while they unpack, the KERNAL does the LOAD, slower. Only a program that
uses $0293-$02B1 stops (turn the fast LOAD off for it). During a LOAD the sprites
are not shown and RUN/STOP does not work. Programs with their own fast loader
are not affected.

## Supported files

| Extension | Type | Action |
|---|---|---|
| `.crt` | Cartridge image | Run (see the supported types below) |
| `.rom`, `.bin` | Raw ROM image | Run: "CBM80" at `$8004` → 8K or 16K cartridge, otherwise Ultimax (4K/8K images mirrored). Larger images with 8K banks: see below. C128 cartridges are not supported |
| `.prg`, `.p00` | Program | Load and run, transferred by the launcher |
| `.d64`, `.d71`, `.d81` | Disk image | Browse, load a program |
| `.t64` | Tape image | Browse, load a program |

A raw image has no information about the cartridge type. Images with 8K banks
are recognized from the bank with "CBM80" at `$8004`,
which must also have a write to `$DE00`:

| "CBM80" in | Size | Started as |
|---|---|---|
| First bank | 24K-1M, multiple of 8K | Magic Desk |
| Last bank | 16K, 32K, 64K | Hucky (RGCD with the banks in reverse order) |

This is a guess: other cartridges (e.g. RGCD, Ocean) can look like a Magic Desk
and not start. Use a CRT file for them.

## Supported cartridge types

| CRT ID | Cartridge | Notes |
|---:|---|---|
| 0 | Normal cartridge | 8K, 16K, Ultimax |
| 1 | Action Replay 4.2, 5, 6 | button 1 = freezer; the fast loader speeds up a disk drive on the serial port, not the files on the SD card |
| 3 | Final Cartridge III, III+ | button 1 = freezer; the fast loader speeds up a disk drive on the serial port, not the files on the SD card |
| 4 | Simons' BASIC | |
| 5 | Ocean | up to 512K, PSRAM |
| 7 | Fun Play, Power Play | |
| 8 | Super Games | |
| 10 | Epyx FastLoad | speeds up a disk drive on the serial port, not the files on the SD card |
| 11 | Westermann Learning | |
| 12 | Rex Utility | |
| 13 | Final Cartridge I | |
| 15 | C64 Game System, System 3 | up to 512K, PSRAM |
| 16 | Warp Speed | |
| 17 | Dinamic | |
| 18 | Zaxxon, Super Zaxxon | |
| 19 | Magic Desk, Domark, HES Australia | up to 1 MB, PSRAM |
| 20 | Super Snapshot 5 | 32K RAM; button 1 = freezer; the fast loader speeds up a disk drive on the serial port, not the files on the SD card |
| 21 | Comal-80 | |
| 32 | EasyFlash | up to 1 MB, PSRAM, EAPI save file, EF3 USB registers |
| 43 | Prophet64 | |
| 57 | RGCD, Hucky | |
| 60 | GMod2 | up to 512K, PSRAM, EEPROM save file |
| 85 | Magic Desk 16 (Magic Desk 2) | 16K banks, up to 2 MB, PSRAM |

"PSRAM": images larger than the SRAM buffer (448K) are loaded into the PSRAM,
if the board has one (see [PSRAM](#psram)).

### EasyFlash

- Flash writes and erases through the EAPI are supported: the EAPI of the
  cartridge is replaced by the Kung Fu Flash EAPI driver, served by the
  RP2350.
- Changes are written to `/SAVES/<hash>-<name>.sav`, one second after the
  last write and before another file is started. The CRT file is never
  modified: delete the `.sav` file to restore the original cartridge.
- `<hash>` (8 hex digits) comes from the CRT data, `<name>` is the CRT file
  name, only to recognize the file. The same cartridge finds its save file
  wherever it is started from: another directory, another file name, sent by
  Meatloaf over the SPI link. Two different cartridges with the same name have
  two save files. The header of the save file is checked too (size and hash).
- A `<name>.sav` next to the CRT (older versions) is applied and moved to
  `/SAVES` when the CRT is started.
- The EF3 USB registers (`$DE09`, `$DE0A`) are emulated: the launcher uses
  them to load programs.

### GMod2

- 8K banks at `$8000`, up to 512K.
- The M93C86 serial EEPROM (2K, Microwire) is emulated, with all its
  commands (READ, WRITE, ERASE, EWEN, EWDS, ERAL, WRAL).
- The EEPROM is kept in `/SAVES/<hash>-<name>.eep` (2K, raw), found by the CRT
  data as the EasyFlash save files (a `<name>.eep` next to the CRT is moved
  there). It is loaded when the cartridge starts and written one second after
  the last change.
- The flash write mode is not emulated: games that save to the flash
  instead of the EEPROM do not keep their data.

## REU

A REU is emulated for the programs, 1 MB on the boards with the PSRAM, 256K
(like the Commodore 1764) on the others. PRG and P00 files and the programs of
disk and tape images are started with it: nothing to do.

- To start a program without the REU, select it with SHIFT+RETURN, then "Run
  without REU".
- To have it always off: F5 (Settings), `reu=0` in the configuration file, or
  `reu off` in the debug shell. The options menu has then "Run with REU support".
- While the REU is on, the EF3 USB registers are not available to the program.
- The REU memory is in the PSRAM or, without it, in the SRAM of the RP2350. The
  REU is not available with cartridge images (they use the same memory, and
  many of them the same I/O area, `$DF00-$DFFF`).
- With 1 MB an address wraps inside its 512K half during a transfer, like the
  real REUs expanded over 512K.
- Every access to the PSRAM is checked with a second read and repeated if it
  differs: the debug shell command `reu` shows the number of retries.
- Transfers (C64 to REU, REU to C64, swap, verify) run at one byte per C64
  cycle (swap: two cycles), the 6510 is stopped with the DMA line. The bus
  cycles are generated by the PIO (`src/reu_bus.pio`); the transfer waits while
  the VIC-II uses the bus.
- A transfer starts in the cycle after the command, like the real REU:
  programs synchronized to the raster depend on it.
- Autoload, fixed addresses and the start with a write to `$FF00` are
  supported.
- The interrupts (end of block, verify error) drive the IRQ line, open drain.
- The memory is cleared when the program is started.
- `utils/mkprg_reutest.py` builds a test program.

## PSRAM

Boards with the 8 MB QSPI PSRAM (APS6404L) can run cartridge images larger
than the SRAM buffer (448K): Magic Desk 16 up to 2 MB, EasyFlash and Magic
Desk up to 1 MB, Ocean, C64 Game System and GMod2 up to 512K.

- The image is loaded into the PSRAM and checked after the load.
- The PSRAM is too slow to serve a bus cycle: the SRAM buffer becomes a cache
  of 8K chunks (55 chunks), or 16K chunks for Magic Desk 16 (27 chunks). Bank
  0 is always kept in the cache.
- A bank register write that selects a chunk not in the cache stops the C64
  CPU with the DMA line while the chunk is copied (about 0.35-0.7 ms per 8K);
  the VIC-II keeps running.
- The PSRAM is detected at boot. Without it, the largest image is 448K.

## Bus timing calibration

The RP2350 samples the C64 bus after a short delay from every PHI2 edge
(**edge delay**) and keeps driving the data bus for a while after the end of
a phase (**hold time**). The right values depend on the C64 (board revision,
PLA type). The defaults (edge 10, hold 5 cycles of 4 ns) work on a C64C and
on a breadbin with a GAL PLA; the calibration cartridge finds the values for
your C64.

1. Build the calibration CRT:
   ```
   python3 utils/mkcart_buscal.py bus_calibration.crt
   ```
2. Copy it to the SD card and start it from the menu.
3. GOCart.64 restarts the C64 with a test program for every pair of the grid
   (edge 0-30, hold 0-20 cycles). The C64 screen shows the result map while
   the scan runs (a few minutes).
4. The chosen pair (the mean of the working pairs, checked again) is saved
   in the configuration file and shown on the screen.

The test program checks ROM reads in 16K and Ultimax mode (also with other
VIC-II banks and the display off), the IO2 RAM, code running from IO2, VIC-II
fetches from the cartridge in Ultimax mode and write bursts to I/O registers
(no spurious cartridge register writes). A pair fails on any error, or if
the C64 crashes.

The values can also be set from the debug shell (`bus edge <n> hold <n> save`).

## Configuration file

`/.gocart64.cfg` on the SD card, written by GOCart.64:

| Key | Meaning |
|---|---|
| `path=`, `file=` | Directory and file of the last launched file (the menu starts there) |
| `bus_edge=` | Edge delay in cycles (only if not the default) |
| `bus_hold=` | Hold time in cycles (only if not the default) |
| `reu=0` | Programs started without the REU |
| `clean=0` | C64 not cleared before every launch |
| `autostart=` | Full path of the file started at power on (see Autostart) |
| `boot_cmd=` | BASIC command typed at power on (see Boot command); uppercase letters are the normal letters, lowercase the graphic characters |
| `boot_run=0` | No RUN after the boot command |
| `fastload=0` | No JiffyDOS fast LOAD with the boot command |

## Hardware

GOCart.64 runs on a WeAct Studio RP2350B Core board (RP2350B, 16 MB flash).
The board definitions are in `boards/`:

| Board | Description |
|---|---|
| `weact_rp2350b_core` | Without PSRAM (GPIO 47 not used) |
| `weact_rp2350b_core_psram_cs47` | 8 MB PSRAM. Its footprint has the chip select on GPIO 0 (C64 A0): it is rewired to GPIO 47 (QMI CS1) |
| `weact_rp2350b_core_psram_cs0` | 8 MB PSRAM, chip select on GPIO 0, no change to the WeAct board. Only for the PCB with the C64 bus on GPIO 1-31 |

The first two use the same PCB. Do not use `cs0` on it: GPIO 0 is C64 A0 there,
and the chip select would drive it.

### Pin assignment

GPIOs that depend on the PCB:

| Function | `core`, `cs47` | `cs0` |
|---|---|---|
| C64 A0-A15 | 0-15 | 1-16 |
| R/W | 16 | 17 |
| ROML, ROMH | 17, 18 | 18, 19 |
| IO1, IO2 | 19, 20 | 20, 21 |
| PHI2 | 21 | 22 |
| BA | 22 | 23 |
| C64 D0-D7 | 23-30 | 24-31 |
| NMI | 31 | 39 |
| PSRAM CS | 47 | 0 |

The other ones:

| Function | GPIO |
|---|---|
| IRQ, RESET | 32, 33 |
| DMA | 38 |
| GAME, EXROM | 44, 45 |
| SD card (SPI0): SCK, TX, RX, CS | 34, 35, 36, 37 |
| EXT header (SPI1 slave): RX, CS, SCK, TX | 40, 41, 42, 43 |
| Debug UART1 (debug builds without `EXT_SPI`): TX, RX | 42, 43 |
| Button 1 (freezer), to GND | 46 |

## Building

Requirements:

- [Pico SDK](https://github.com/raspberrypi/pico-sdk) (path set in
  `CMakeLists.txt`: `/usr/share/pico-sdk`)
- ARM GCC toolchain (`arm-none-eabi-gcc`), CMake
- [cc65](https://cc65.github.io/) for the C64 launcher
- `uf2conv` to build the UF2 image (optional)
- Python 3 for the utilities

CMake builds the C64 launcher (`launcher/CMakeLists.txt`) and the firmware,
then appends the launcher to the firmware image:

```
# board without PSRAM
cmake -B build/release -DPICO_BOARD=weact_rp2350b_core
cmake -B build/debug -DPICO_BOARD=weact_rp2350b_core -DDEBUG=ON

# board with PSRAM (chip select on GPIO 47; new PCB: ..._psram_cs0)
cmake -B build/release -DPICO_BOARD=weact_rp2350b_core_psram_cs47
cmake -B build/debug -DPICO_BOARD=weact_rp2350b_core_psram_cs47 -DDEBUG=ON

make -C build/release
```

cc65 is searched in the `PATH`; options:

| Option | Meaning |
|---|---|
| `-DCC65_BIN_DIR=<dir>` | Directory of the cc65 binaries |
| `-DCC65_HOME=<dir>` | cc65 directory with `include/`, `asminc/`, `lib/` (a cc65 built from source is found from its binaries) |
| `-DGOCART_LAUNCHER_VERSION=<x.y>` | Version shown by the launcher (default 1.0) |
| `-DGOCART_LAUNCHER_THEME=<n>` | Launcher color theme, see `launcher/screen.h` (default 1) |

Without `uf2conv`, only the `.img.bin` image is built.

The sources are collected with `file(GLOB)`: run `cmake` again after adding
a source file.

Outputs in the build directory:

| File | Content |
|---|---|
| `GOCart.64.img.uf2` | Firmware and launcher, to copy to the board in BOOTSEL mode |
| `GOCart.64.img.bin` | Firmware and launcher, to program at `0x10000000` (e.g. with OpenOCD) |

With OpenOCD and a CMSIS-DAP probe:

```
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 20000"
program build/debug/GOCart.64.img.bin 0x10000000 verify reset
```

## Debug shell

Debug builds (`-DDEBUG=ON`) have a command shell on the USB serial port and
on UART1 (GPIO 42 TX, 43 RX). With `-DEXT_SPI=ON` these pins are used by the SPI
link and the shell is on USB only.

| Command | Description |
|---|---|
| `ls`, `lss`, `cd <dir>` | List the SD card (`lss`: sorted), change directory |
| `load <file>` | Start a file (CRT, PRG, ROM...) |
| `menu` | Back to the launcher menu |
| `reset c64` / `reset pico` | Reset the C64 or the RP2350 |
| `test [start] [pattern] [noclean]` | Start every supported file of the current directory in turn, results in a log file |
| `clean [on \| off]` | Clean start before every launch, or run it now |
| `bus [edge <n>] [hold <n>] [default] [save]` | Bus timing values |
| `bus scan <file.crt> [seconds [from to [step [repeat]]]]` | Start an EasyFlash CRT with every edge delay value; crashes (JAM, BRK) are detected |
| `psram [test [kb]]` | PSRAM information and memory test |
| `reu [on \| off \| basic \| sample <ns> \| bawrite <on \| off>]` | REU registers and transfer counters; start the programs with or without the REU (saved); start BASIC with the REU; time from the PHI2 edge to the data sample; write cycle with BA just gone low, like the real REU |
| `freeze` | Freezer button of the running cartridge (Action Replay, Final Cartridge III, Super Snapshot 5) |
| `cputrace ...` | EasyFlash CPU trace (`EF_DEBUG_CPU_TRACE` in `include/bus_diag.h`): every bus cycle recorded, with triggers on addresses, JAM and BRK |
| `info` | Memory usage |

## SPI link

GOCart.64 is an SPI slave (EXT header, mode 3, 16 MHz max, 3.3 V) for an external
controller, that sends a CRT file and starts it. The protocol is described in
[docs/spi_protocol.md](docs/spi_protocol.md). It is always enabled in the release
builds, in the debug ones with `-DEXT_SPI=ON`.

- With the PSRAM a file to start is received in the PSRAM and started from there:
  the transfer is faster and does not write the CRT on the SD card. The saves
  (EasyFlash `.sav`, GMod2 `.eep`) are still written in `/SAVES`, shared with the
  same CRT started from the SD card; without the SD card they are lost at power
  off. The controller can ask for the copy of the CRT on the SD card
  ("store" flag), to have it in the menu.
- Otherwise, and for a file not to start, the file is stored in `/REMOTE` on the
  SD card and then started.

`utils/spi_send.py` sends a file from a PC with an FTDI adapter (FT232H, FT2232H
or FT4232H, with [pyftdi](https://github.com/eblot/pyftdi)); the wiring is in the
script. `--store` asks for the copy of the CRT on the SD card, `--no-start` only
stores it.

## Utilities

| Script | Description |
|---|---|
| `utils/mkcart_buscal.py` | Bus timing calibration CRT |
| `utils/mkcart_banktest.py` | Bank test CRTs for Ocean, C64 Game System, Magic Desk, GMod2, Magic Desk 16 (512K-2 MB, for the PSRAM) |
| `utils/mkcart_ss5test.py` | Super Snapshot 5 test CRT (banks, modes, RAM, freezer, no disk drive needed) |
| `utils/mkcart_artest.py` | Action Replay test CRT (banks, modes, RAM, freezer, no disk drive needed) |
| `utils/mkcart_fc3test.py` | Final Cartridge III test CRT (banks, modes, NMI line, freezer, no disk drive needed) |
| `utils/mkcart_epyxtest.py` | Epyx FastLoad test CRT (ROM on/off timing, no disk drive needed) |
| `utils/mkcart_readtest.py`, `utils/mkcart_copytest.py` | EasyFlash ROM read test CRTs |
| `utils/mkcart_streamtest.py` | EF3 USB transfer test CRT (with the VIC-II stealing the bus) |
| `utils/mkprg_reutest.py` | REU test PRG (all the transfer types, with badlines and sprites) |
| `utils/spi_send.py` | Send a CRT file with the SPI link (FTDI adapter) |
| `utils/c64_clean.s` | 6502 source of the clean start (C64 memory filled with the power-on pattern) |
| `utils/crt_scan.py` | List the hardware type of every CRT file in a directory tree |
| `utils/ef_repack.py` | Split large EasyLoader EasyFlash compilations into smaller CRT files |

## Source layout

| Path | Content |
|---|---|
| `src/cartridge.cpp` | Cartridge handlers (one bus loop per type, on core1), `run_cart()` |
| `include/c64_bus.h` | Generic bus loop, bus timing |
| `include/reu_engine.h` | REU registers and transfers (no SDK dependency) |
| `src/reu.cpp`, `src/reu_bus.pio` | REU bus cycles (PIO), start and stop |
| `src/ef_cache.cpp` | Chunk tables and SRAM/PSRAM cache |
| `src/ef_save.cpp` | EasyFlash save files, GMod2 EEPROM files |
| `src/bus_diag.cpp` | Bus calibration, bus scan, CPU trace |
| `include/CRTParser.h` | CRT parser |
| `src/psram.cpp` | PSRAM detection and setup |
| `src/menu*.cpp` | Menu, SD card, D64 and T64 browsing |
| `src/ext_link.cpp`, `src/ext_spi.cpp` | SPI link: protocol, SPI slave |
| `src/shell.cpp` | Debug shell |
| `launcher/` | C64 launcher (cc65), from Kung Fu Flash |
| `boards/` | Board definitions |

## Credits

- [Kung Fu Flash](https://github.com/KimJorgensen/KungFuFlash) by Kim
  Jørgensen: launcher, menu and EAPI driver
- [no-OS-FatFS-SD-SDIO-SPI-RPi-Pico](https://github.com/carlk3/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico)
  by Carl Kugler: SD card and FAT file system

## License

MIT License, see [LICENSE](LICENSE). Code taken from other projects keeps
its own license.
