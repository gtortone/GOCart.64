#!/usr/bin/env python3
"""Send a CRT file to GOCart.64 with the SPI link (docs/spi_protocol.md),
from a PC with an FTDI adapter that has the MPSSE engine: FT232H, FT2232H,
FT4232H (not FT232R). Requires pyftdi (pip install pyftdi).

Wiring (channel A), 3.3 V levels:

   FTDI          EXT header
   ADBUS0 (SCK)  SCK  GPIO 42
   ADBUS1 (DO)   RX   GPIO 40
   ADBUS2 (DI)   TX   GPIO 43
   ADBUS3 (CS)   CS   GPIO 41
   GND           GND

Examples:
   spi_send.py --status
   spi_send.py game.crt
   spi_send.py --no-start --errors 5 game.crt
   spi_send.py --store game.crt

A file to start is received in the PSRAM of GOCart.64, if it has one, and not
stored on its SD card (the saves still go to the SD card): --store asks for the
copy of the CRT on the SD card too, to have it in the menu.
"""

import argparse
import os
import random
import struct
import sys
import time
import zlib

PROTOCOL_VERSION = 1
REQUEST_SIZE = 528
RESPONSE_SIZE = 64
BLOCK = 512

CMD_STATUS, CMD_BEGIN, CMD_DATA, CMD_END, CMD_ABORT = 0x01, 0x10, 0x11, 0x12, 0x13

BEGIN_FLAG_START, BEGIN_FLAG_STORE = 0x01, 0x02
FLAG_PSRAM, FLAG_SD, FLAG_IN_PSRAM = 0x0001, 0x0002, 0x0004

STATES = ["IDLE", "RECEIVING", "STORED", "STARTING", "RUNNING", "ERROR"]
ST_IDLE, ST_RECEIVING, ST_STORED, ST_STARTING, ST_RUNNING, ST_ERROR = range(6)

ERRORS = ["no error", "unknown command or payload not valid", "protocol version not supported",
          "file name not valid", "file too large, or wrong size", "not a CRT file",
          "SD card missing or not writable", "SD card full", "wrong CRC of the file",
          "file stored, but the cartridge cannot be started", "wrong session", "timeout"]

NO_ANSWER_TIMEOUT = 10.0      # seconds
RETRY_DELAY = 0.001           # seconds, after a transaction without answer
MAX_NAME_BYTES = 127


class LinkError(Exception):
    pass


class FtdiSpi:
    """SPI master on the MPSSE engine, one frame for every CS pulse.

    The MPSSE has no SPI mode 3. SCK is driven low by a pin command after CS,
    then the bytes are clocked as in mode 0: the slave sees the same edges as
    in mode 3 (output on the falling edge, sample on the rising one). At the end
    CS goes high before SCK, so there is no additional clock edge to sample.
    """

    SCK, DO, DI, CS = 0x01, 0x02, 0x04, 0x08
    DIRECTION = SCK | DO | CS

    def __init__(self, url, frequency):
        try:
            from pyftdi.ftdi import Ftdi
        except ImportError:
            raise LinkError("pyftdi not found (pip install pyftdi)")
        self.ftdi = Ftdi()
        idle = self.CS | self.SCK
        self.frequency = self.ftdi.open_mpsse_from_url(
            url, direction=self.DIRECTION, initial=idle, frequency=frequency)

        def pins(value, repeat=1):
            return bytes((Ftdi.SET_BITS_LOW, value, self.DIRECTION)) * repeat

        # the repetitions are a short delay (CS setup and hold time)
        self.prolog = (pins(idle) + pins(self.SCK, 10) + pins(0) +
                       struct.pack("<BH", Ftdi.RW_BYTES_PVE_NVE_MSB, REQUEST_SIZE - 1))
        self.epilog = pins(0, 10) + pins(self.CS) + pins(idle) + bytes((Ftdi.SEND_IMMEDIATE,))

    def transfer(self, frame):
        self.ftdi.write_data(self.prolog + frame + self.epilog)
        data = self.ftdi.read_data_bytes(REQUEST_SIZE, 4)
        if len(data) != REQUEST_SIZE:
            raise LinkError("FTDI: %d bytes received instead of %d" % (len(data), REQUEST_SIZE))
        return bytes(data)

    def close(self):
        self.ftdi.close()


class Response:
    def __init__(self, data):
        (self.magic, self.version, self.ack_seq, self.next_offset, self.session,
         self.state, self.error, self.flags, self.max_size) = struct.unpack_from("<BBHIHBBHI", data)

    @staticmethod
    def parse(data):
        """Response, or None if it is not valid (slave busy or absent)"""
        crc, = struct.unpack_from("<I", data, RESPONSE_SIZE - 4)
        if data[0] != 0x67 or crc != zlib.crc32(data[:RESPONSE_SIZE - 4]):
            return None
        return Response(data)

    def state_name(self):
        return STATES[self.state] if self.state < len(STATES) else "state %d" % self.state

    def error_name(self):
        return ERRORS[self.error] if self.error < len(ERRORS) else "error %d" % self.error


class Link:
    def __init__(self, spi, error_rate=0.0, verbose=False, pause=0.0):
        self.spi = spi
        self.error_rate = error_rate
        self.verbose = verbose
        self.pause = pause           # seconds between two transactions
        self.next_time = 0.0         # start of the next transaction, not before
        self.seq = 0
        self.session = 0
        self.transactions = 0
        self.invalid = 0
        self.last_valid = time.monotonic()

    def request(self, cmd, offset=0, payload=b""):
        """One transaction. Returns the response to the previous request"""
        self.seq = (self.seq + 1) & 0xFFFF
        session = 0 if cmd == CMD_STATUS else self.session
        frame = struct.pack("<BBHIHH", 0x47, cmd, self.seq, offset, len(payload), session)
        frame += payload.ljust(BLOCK, b"\0")
        frame += struct.pack("<I", zlib.crc32(frame))

        # test: damage a bit of the request
        if random.random() < self.error_rate:
            i = random.randrange(REQUEST_SIZE)
            frame = frame[:i] + bytes((frame[i] ^ (1 << random.randrange(8)),)) + frame[i + 1:]

        # time for GOCart.64 to process the previous request (SD card write)
        delay = self.next_time - time.monotonic()
        if delay > 0:
            time.sleep(delay)

        data = self.spi.transfer(frame)
        self.transactions += 1
        rsp = Response.parse(data)
        now = time.monotonic()
        self.next_time = now + (self.pause if rsp else max(self.pause, RETRY_DELAY))
        if rsp:
            self.last_valid = now
            if self.verbose:
                print("cmd %02X offset %7d -> %s next %d error %d" %
                      (cmd, offset, rsp.state_name(), rsp.next_offset, rsp.error))
        else:
            self.invalid += 1
            if self.verbose:
                print("cmd %02X offset %7d -> not valid: %s..." % (cmd, offset, data[:16].hex(" ")))
            if now - self.last_valid > NO_ANSWER_TIMEOUT:
                raise LinkError("no answer from GOCart.64 (first bytes received: %s)" % data[:16].hex(" "))
        return rsp

    def status(self):
        """Current status: a valid response is always up to date only if the
        request before it was a STATUS too"""
        while not self.request(CMD_STATUS):
            pass
        while True:
            rsp = self.request(CMD_STATUS)
            if rsp:
                return rsp

    def send(self, name, data, start=True, progress=None, store=False):
        """Send a file, returns the final response. store: on the SD card also if
        GOCart.64 has the PSRAM (a file that is not started is always stored)"""
        rsp = self.status()
        if rsp.version != PROTOCOL_VERSION:
            raise LinkError("protocol version %d not supported" % rsp.version)
        if len(data) > rsp.max_size:
            raise LinkError("file too large (max %d bytes)" % rsp.max_size)

        # open the session
        while self.session in (0, rsp.session):
            self.session = random.randrange(1, 0x10000)
        flags = (BEGIN_FLAG_START if start else 0) | (BEGIN_FLAG_STORE if store else 0)
        begin = struct.pack("<BBHI", PROTOCOL_VERSION, flags, 0, len(data)) + name + b"\0"
        while True:
            self.request(CMD_BEGIN, 0, begin)
            rsp = self.request(CMD_STATUS)
            if rsp and rsp.session == self.session:
                break

        size = len(data)
        end = struct.pack("<II", size, zlib.crc32(data))
        offset = 0
        while True:
            if offset < size:
                rsp = self.request(CMD_DATA, offset, data[offset:offset + BLOCK])
            else:
                rsp = self.request(CMD_END, 0, end)
            if not rsp:
                continue                 # not received: same request again
            if rsp.session != self.session:
                raise LinkError("GOCart.64 has been reset during the transfer")
            if rsp.state != ST_RECEIVING:
                break
            if progress:
                progress(rsp.next_offset, size)
            # the response does not include the request just sent
            if offset == rsp.next_offset:
                offset = min(offset + BLOCK, size)
            else:
                offset = rsp.next_offset

        while rsp is None or rsp.state == ST_STARTING:
            time.sleep(0.1)
            rsp = self.request(CMD_STATUS)
        return rsp


def crt_name(path):
    """File name accepted by GOCart.64"""
    name = os.path.basename(path)
    base = name[:-4] if name.lower().endswith(".crt") else name
    base = "".join("_" if c in '/\\:*?"<>|' or ord(c) < 0x20 or ord(c) == 0x7F else c for c in base)
    base = base.lstrip(".") or "cartridge"
    raw = base.encode("utf-8", "replace")[:MAX_NAME_BYTES - 4]
    return raw.decode("utf-8", "ignore").encode("utf-8") + b".crt"


def main(argv=None, spi=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("file", nargs="?", help="CRT file")
    parser.add_argument("--url", default="ftdi://ftdi:2232h/1", help="pyftdi URL (default: %(default)s)")
    parser.add_argument("--freq", type=float, default=10e6,
                        help="SCK in Hz, max 16 MHz (default: %(default).0f), the FTDI has 30 MHz / n")
    parser.add_argument("--name", help="file name on the SD card")
    parser.add_argument("--no-start", action="store_true", help="only store the file")
    parser.add_argument("--store", action="store_true",
                        help="store the CRT on the SD card also when it is received in the PSRAM")
    parser.add_argument("--status", action="store_true", help="show the status of GOCart.64")
    parser.add_argument("--pause", type=float, default=0.0, metavar="MS",
                        help="pause between two transactions in ms (default: %(default)s)")
    parser.add_argument("--errors", type=float, default=0, metavar="PERCENT", help="test: damage some requests")
    parser.add_argument("-v", "--verbose", action="store_true", help="show every transaction")
    args = parser.parse_args(argv)
    if not args.file and not args.status:
        parser.error("no file")
    if not 0 <= args.errors < 100:
        parser.error("--errors: 0-99")
    if not 0 <= args.pause <= 1000:
        parser.error("--pause: 0-1000")

    own_spi = None
    t0 = None
    try:
        data = b""
        if args.file:
            with open(args.file, "rb") as f:
                data = f.read()
            if data[:16] != b"C64 CARTRIDGE   ":
                raise LinkError("%s is not a CRT file" % args.file)

        if spi is None:
            own_spi = spi = FtdiSpi(args.url, args.freq)
            print("SCK %.2f MHz" % (spi.frequency / 1e6))
        link = Link(spi, args.errors / 100, args.verbose, args.pause / 1000)
        t0 = time.monotonic()

        if args.status:
            rsp = link.status()
            print("protocol %d, %s, %s, PSRAM: %s, SD card: %s, max file size: %d" %
                  (rsp.version, rsp.state_name(), rsp.error_name(), "yes" if rsp.flags & FLAG_PSRAM else "no",
                   "yes" if rsp.flags & FLAG_SD else "no", rsp.max_size))
        if not args.file:
            return 0

        name = crt_name(args.name or args.file)
        print("sending %s (%d bytes)" % (name.decode(), len(data)))

        def progress(done, size):
            if not args.verbose and sys.stdout.isatty():
                print("\r%3d%%" % (done * 100 // size), end="", flush=True)

        t_send = time.monotonic()
        rsp = link.send(name, data, not args.no_start, progress, args.store)
        rate = len(data) / 1024 / (time.monotonic() - t_send)
        print("\r%s%s, %d transactions, %d without answer, %.0f KB/s" %
              (rsp.state_name(), " (PSRAM)" if rsp.flags & FLAG_IN_PSRAM else "",
               link.transactions, link.invalid, rate))
        if rsp.state not in (ST_STORED, ST_RUNNING):
            raise LinkError(rsp.error_name())
        return 0
    except (LinkError, OSError) as e:
        print("\nerror: %s" % e, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("\ninterrupted", file=sys.stderr)
        return 1
    finally:
        # FTDI setup not included
        if t0 is not None:
            print("time: %.2f seconds" % (time.monotonic() - t0))
        if own_spi:
            own_spi.close()


if __name__ == "__main__":
    sys.exit(main())
