# SPI link protocol

Version 1. Slave: `src/ext_link.cpp`, `src/ext_spi.cpp`; master for a PC:
`utils/spi_send.py`

An external controller (the *master*, e.g. a Meatloaf on an ESP32) sends a CRT
file to GOCart.64 (the *slave*), which stores it on its SD card and starts it.
Only CRT files are transferred.

Principles:

- the master sends frames of a fixed size, the slave never starts a transfer
- every response contains `next_offset`, the next byte of the file that the
  slave expects: a lost or damaged frame is sent again from there
- the file is started only when it is complete and its CRC is correct
- the running cartridge is not disturbed until the new one is started

All the multi-byte fields are little endian. Reserved fields are sent as 0 and
ignored by the receiver.

## 1. Physical layer

### Connections

The names of the EXT header pins are those of the RP2350 SPI1 in slave mode:
RX is the data input of the slave.

| EXT header | GPIO | Direction | Master signal |
|---|---|---|---|
| RX | 40 | master -> slave | MOSI |
| CS | 41 | master -> slave | CS, active low |
| SCK | 42 | master -> slave | SCK |
| TX | 43 | slave -> master | MISO |
| GND | | | GND |

- 3.3 V signals only: GPIO 40-43 are **not** 5 V tolerant.
- A resistor in series on every signal (e.g. 220-470 ohm) is recommended: the
  master can be powered while the C64 is off, and would feed the RP2350 through
  its pins.
- The master needs a pull-up on CS, to keep it high during its own reset.
- GPIO 42/43 are also the debug UART: the debug builds have the SPI link only with
  `-DEXT_SPI=ON`, and then no UART. The release builds always have it.

### SPI settings

| Parameter | Value |
|---|---|
| Mode | 3 (CPOL = 1, CPHA = 1) |
| Bit order | MSB first |
| SCK | 16 MHz max |
| CS low to first SCK edge | 1 us min |
| Last SCK edge to CS high | 1 us min |
| CS high between two transactions | 20 us min |

Mode 3 is required to keep CS low for a whole frame: with CPHA = 0 the SPI slave
of the RP2350 needs a CS pulse after every byte. The maximum SCK is
`clk_peri` / 12 = 20.8 MHz: `clk_peri` is set to 250 MHz in `board_setup()` (the
Pico SDK default is 48 MHz, only 4 MHz for SCK). 16 MHz is the highest frequency
tested, with a Meatloaf on an ESP32-S3.

## 2. Transactions

A transaction is one CS low period of exactly **528 bytes**. In the same
transaction the master sends a request, and receives in the first 64 bytes the
response prepared by the slave *before* the transaction. The other 464 bytes
received are not defined.

A response is therefore about the **last request processed**, not about the one
being sent. To read the result of a request the master makes another transaction
(the next request, or `STATUS`).

The slave is ready for one transaction at a time. While it is busy (SD card
write, cartridge start) it does not answer, and the request is lost: the
response received has a wrong magic number or CRC. No READY signal is needed.

| Received by the master | Meaning |
|---|---|
| Valid response | The slave was ready, the request was received (its CRC may still be wrong) |
| Not valid response | Request to be considered lost, send it again |

The slave drops, without any change to its state or response, a request with a
wrong length (checked when CS goes high), magic number or CRC.

## 3. Request

| Offset | Size | Field | Description |
|---|---|---|---|
| 0 | 1 | `magic` | `0x47` |
| 1 | 1 | `cmd` | Command |
| 2 | 2 | `seq` | Sequence number, changed by the master at every new request |
| 4 | 4 | `offset` | `DATA`: position in the file, else 0 |
| 8 | 2 | `length` | Bytes used in the payload, 0-512 |
| 10 | 2 | `session` | Session number (see `BEGIN`), 0 for `STATUS` |
| 12 | 512 | `payload` | Padded with 0 |
| 524 | 4 | `crc` | CRC-32 of the bytes 0-523 |

## 4. Response

| Offset | Size | Field | Description |
|---|---|---|---|
| 0 | 1 | `magic` | `0x67` |
| 1 | 1 | `version` | Protocol version, 1 |
| 2 | 2 | `ack_seq` | `seq` of the last request processed, 0 after a reset |
| 4 | 4 | `next_offset` | Next byte of the file expected |
| 8 | 2 | `session` | Session of the last `BEGIN`, 0 after a reset |
| 10 | 1 | `state` | State (section 6) |
| 11 | 1 | `error` | Error code (section 7) |
| 12 | 2 | `flags` | Bit 0: PSRAM present; bit 1: SD card mounted; bit 2: the file of the session is in the PSRAM, not on the SD card (section 10) |
| 14 | 4 | `max_size` | Maximum size of a CRT file, in bytes |
| 18 | 42 | reserved | 0 |
| 60 | 4 | `crc` | CRC-32 of the bytes 0-59 |

`max_size` is 2162688 (2 MB plus the CRT headers). A smaller file can still be
refused when it is started, e.g. if its type is not supported or if it does not
fit in the memory of a board without PSRAM.

### CRC-32

The one of zlib, Ethernet and PNG: polynomial `0x04C11DB7` reflected
(`0xEDB88320`), initial value and final XOR `0xFFFFFFFF`. The CRC of the ASCII
string `123456789` is `0xCBF43926`.

## 5. Commands

| Code | Command | Payload |
|---|---|---|
| `0x01` | `STATUS` | none |
| `0x10` | `BEGIN` | file information |
| `0x11` | `DATA` | file data |
| `0x12` | `END` | size and CRC of the file |
| `0x13` | `ABORT` | none |

`DATA`, `END` and `ABORT` with a session different from the current one are
ignored, with the error `ERR_SESSION`. Every command can be sent again without
side effects.

### STATUS

No action. It is used to detect the slave, to read the result of the previous
request and to keep a session alive while the master waits for the network.

### BEGIN

| Offset | Size | Field | Description |
|---|---|---|---|
| 0 | 1 | `version` | Protocol version, 1 |
| 1 | 1 | `flags` | Bit 0: start the cartridge at the end; bit 1: store it on the SD card also if the slave has the PSRAM (section 10) |
| 2 | 2 | reserved | 0 |
| 4 | 4 | `size` | File size in bytes, 0 if not known |
| 8 | 2-128 | `name` | File name, UTF-8, terminated by 0 |

The master chooses a `session` number different from 0 and from the one in the
last response. A `BEGIN` with the current session number is a repetition and is
ignored; with a new number it cancels the transfer in progress, if any, and
starts a new one in state `RECEIVING` with `next_offset` = 0.

The name has no directory. It must end with `.crt` (any case), it must not start
with `.` or contain control characters or any of `/ \ : * ? " < > |`. The master
replaces the characters not allowed and shortens long names, the slave refuses
them.

### DATA

`length` bytes of the file from `offset`. All the blocks are of 512 bytes, except
the last one that can be shorter: after a shorter block only `END` is accepted.

| `offset` | Action |
|---|---|
| = `next_offset` | Data accepted, `next_offset` increased by `length` |
| < `next_offset` | Repetition, ignored |
| > `next_offset` | A previous block is missing, ignored |

The last two cases are not errors: the master continues from `next_offset`.

The data can be written on the SD card later: an SD error (`ERR_SD`,
`ERR_SD_FULL`) can be reported some requests after the block, at the latest after
`END`.

The first block must start with the CRT signature (`C64 CARTRIDGE` and three
spaces), else the transfer ends with `ERR_NOT_CRT`: this also catches an HTML
error page received in place of the file.

### END

| Offset | Size | Field | Description |
|---|---|---|---|
| 0 | 4 | `size` | File size in bytes |
| 4 | 4 | `crc` | CRC-32 of the whole file |

If `size` is greater than `next_offset` some data is missing: the request is
ignored and the master continues from `next_offset`. Otherwise the slave checks
size and CRC, closes the file and gives it its final name. The new state is
`STORED`, or `STARTING` if the start was requested in `BEGIN`. A file received in
the PSRAM is read back and its CRC checked again (about 0.2 s for 2 MB): the
slave does not answer meanwhile.

### ABORT

The transfer in progress is cancelled and the partial file deleted; the new state
is `IDLE`. Ignored in the other states: it does not stop a cartridge.

## 6. States

| Value | State | Description |
|---|---|---|
| 0 | `IDLE` | No transfer since the reset, or the last one was aborted |
| 1 | `RECEIVING` | Transfer in progress |
| 2 | `STORED` | File stored, start not requested |
| 3 | `STARTING` | File stored (or in the PSRAM), the cartridge is about to be started |
| 4 | `RUNNING` | Cartridge started |
| 5 | `ERROR` | Transfer failed, the reason is in `error` |

```
 IDLE, STORED, RUNNING, ERROR
        |  BEGIN
        v
    RECEIVING ---- error, timeout ---> ERROR
        |  |
        |  +------ ABORT ------------> IDLE
        |  END
        +-- no start --> STORED
        +-- start -----> STARTING ---> RUNNING or ERROR
```

- `STARTING`: the slave waits until the master has read this state, 500 ms at
  most, then starts the cartridge. It does not answer during the start, that can
  take some seconds.
- `RUNNING` is the result of the last transfer. It is not updated if the user
  then goes back to the menu or starts another file.
- `ERROR` is left with a `BEGIN` with a new session number.

## 7. Errors

| Value | Name | Description |
|---|---|---|
| 0 | `ERR_NONE` | No error |
| 1 | `ERR_COMMAND` | Unknown command, or payload not valid |
| 2 | `ERR_VERSION` | Protocol version not supported |
| 3 | `ERR_NAME` | File name not valid |
| 4 | `ERR_SIZE` | File larger than `max_size` or than the size declared |
| 5 | `ERR_NOT_CRT` | Not a CRT file |
| 6 | `ERR_SD` | No SD card, or it cannot be written |
| 7 | `ERR_SD_FULL` | SD card full |
| 8 | `ERR_FILE_CRC` | Wrong CRC of the whole file, or of the data read back from the PSRAM |
| 9 | `ERR_START` | File stored, but the cartridge cannot be started |
| 10 | `ERR_SESSION` | Request of another session |
| 11 | `ERR_TIMEOUT` | No valid request for 10 s during the transfer |

In state `ERROR` the code is the reason of the failure and is kept until the next
`BEGIN`. In the other states it is about the last request only (`ERR_COMMAND`,
`ERR_SESSION`) and the transfer can continue.

## 8. Timing

| Side | Event | Action |
|---|---|---|
| Master | Response not valid | Same request again after 1 ms |
| Master | No valid response for 10 s | Give up |
| Master | No data from the network | `STATUS` at least every 2 s |
| Slave | No valid request for 10 s in `RECEIVING` | Partial file deleted, `ERROR` with `ERR_TIMEOUT` |

A file of 1 MB needs about 2050 transactions of 0.26 ms: 0.5 s at 16 MHz, plus the
SD card writes and the network. The slave writes 4 blocks at a time on the SD card:
it receives one more request during the write, the next ones are lost until the
write ends.

## 9. Master algorithm

```
send STATUS until the response is valid, check version
session = new number, different from 0 and response.session

repeat
   send BEGIN
   send STATUS
until the response is valid and response.session == session

offset = 0
loop
   if offset < size: send DATA at offset
   else:             send END

   if the response is not valid: wait 1 ms, send the same request again
   if response.session != session: slave was reset, start again
   if response.state != RECEIVING: leave the loop

   # the response does not include the request just sent
   if offset == response.next_offset: offset = min(offset + 512, size)
   else:                              offset = response.next_offset

while response.state == STARTING: send STATUS every 100 ms
result: response.state, response.error
```

The blocks are sent without waiting for their confirmation, that is in the
response of the next transaction: without errors there is one transaction for
every block. The master must be able to send again the last two blocks (1 KB
buffer).

If the size is not known (`size` = 0 in `BEGIN`), the master sends `END` when the
network stream ends, and computes the CRC of the file while it is received. The
master must check the HTTP status before `BEGIN`.

### Example

File of 1300 bytes, the second block is damaged on the wire:

| # | Request | `next_offset` in the response | Note |
|---|---|---|---|
| 1 | `BEGIN` | - | Response of the previous session |
| 2 | `STATUS` | 0 | Session open |
| 3 | `DATA` 0 | 0 | |
| 4 | `DATA` 512 | 512 | Damaged, dropped by the slave |
| 5 | `DATA` 1024 | 512 | Ignored, 512 is missing |
| 6 | `DATA` 512 | 512 | Sent again |
| 7 | `DATA` 1024 | 1024 | 276 bytes, last block |
| 8 | `END` | 1300 | |
| 9 | `STATUS` | 1300 | `STARTING` |
| 10 | `STATUS` | 1300 | `RUNNING` |

## 10. Files

- A file to start (`BEGIN` flag bit 0) is received in the PSRAM if the slave
  has one (8 MB), unless the master sets the bit 1 "store": the SD card is not
  used, not even needed, and the transfer is faster. The response flag bit 2
  tells it. The cartridge is started from the PSRAM and is not in the menu; its
  save files (EasyFlash `.sav`, GMod2 EEPROM `.eep`) are written in `/REMOTE`
  with the name sent by the master, as if the CRT were there, and are found
  again when the same cartridge is sent again. Without the SD card the changes
  are lost at power off. The master sets "store" to have the CRT in the menu too.
- Otherwise (no PSRAM, "store", or no start requested) the files are stored in
  `/REMOTE`, created if missing, with the name sent by the master. An existing
  file with the same name is replaced only when the new one is complete.
- During the transfer the data is in `/REMOTE/TRANSFER.TMP`, deleted if the
  transfer fails.
- The save files (EasyFlash `.sav`, GMod2 EEPROM) are next to the CRT as for any
  other file, and are found again if the same cartridge is sent again, from the
  PSRAM or stored. They are applied only if they match the CRT data: a different
  cartridge with the same name ignores them, and replaces them when it saves.
- A transfer to the PSRAM while a cartridge loaded in the PSRAM is running can
  disturb it (both use the PSRAM): it is replaced at the end anyway.

## 11. Test vectors

`STATUS` with `seq` = 1, all the other fields 0:

```
47 01 01 00 00 00 00 00 00 00 00 00  (512 x 00)  F7 F6 A3 A5
```

Response after a reset: `IDLE`, PSRAM present, SD card mounted:

```
67 01 00 00 00 00 00 00 00 00 00 00 03 00 00 00 21 00  (42 x 00)  8C DD 95 07
```

## 12. Extensions

The commands not used in this version are answered with `ERR_COMMAND`. Codes from
`0x20` are reserved for the control of the cartridge (e.g. start a stored file,
menu, reset). Changes not compatible with this document increase `version`.
