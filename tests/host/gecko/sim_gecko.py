#!/usr/bin/env python3
"""A simulated Gecko Bootloader on a pseudo-terminal: the menu, 'C' once a second, XMODEM-CRC, CAN on
a bad image, a forced disconnect, noise. It is our reading of the protocol, not a real stick.

    sim_gecko.py [options]      prints the pty's path, then serves until it is killed
    sim_gecko.py --device PORT  the same on a serial port, for a Tab5 at the other end of a crossed
                                pair of adapters (DTR and RTS do not cross: no --app-running)

A pty has no DTR or RTS. With --app-running the simulator ignores the port until the caller sends
LINES + "<dtr><rts>" markers (test_e2e.c's set_lines does) in the bootloader entry order.
"""
import argparse
import binascii
import os
import pty
import random
import select
import struct
import sys
import termios
import time
import tty
import zlib

SOH, EOT, ACK, NAK, CAN = 0x01, 0x04, 0x06, 0x15, 0x18
LINES = b"\x1bL"


class Gone(Exception):
    pass


class Sim:
    def __init__(self, fd, opts):
        self.fd, self.o = fd, opts
        self.rng = random.Random(1)
        self.image = None           # the last accepted upload
        self.log = []
        self.in_app = opts.app_running
        self.stop = False

    def send(self, data):
        if not self.o.noise:
            os.write(self.fd, data)
            return
        while data:                 # in small pieces
            n = self.rng.randint(1, 5)
            os.write(self.fd, data[:n])
            data = data[n:]
            time.sleep(0.001)

    def junk(self):
        return bytes(self.rng.choice(b"xyz~#\x00\xf0") for _ in range(9)) if self.o.noise else b""

    def read(self, n, timeout):
        """Up to n bytes, fewer only when the time is up."""
        out, end = b"", time.monotonic() + timeout
        while len(out) < n:
            left = end - time.monotonic()
            if self.stop:
                raise Gone
            if left <= 0 or not select.select([self.fd], [], [], min(left, 0.05))[0]:
                if left <= 0:
                    break
                continue
            try:
                got = os.read(self.fd, n - len(out))
            except OSError as e:
                raise Gone from e
            if not got:
                raise Gone
            out += got
        return out

    def menu(self):
        self.send(self.junk() + b"\r\nGecko Bootloader v%s\r\n1. upload gbl\r\n2. run\r\n3. ebl info\r\nBL > "
                  % self.o.version.encode())

    def app(self):
        """The application: silent. Waits for the DTR/RTS entry."""
        seen, buf = [], b""
        while True:
            buf += self.read(1, 3600)
            if len(buf) >= 4 and buf[-4:-2] == LINES:
                seen.append(buf[-2:].decode("ascii", "replace"))
                if seen[-3:] == ["01", "10", "00"] and not self.o.no_entry:
                    self.log.append("entered")
                    self.in_app = False
                    return
                buf = b""

    def abort(self, code):
        self.log.append("aborted %02X" % code)
        self.send(bytes([CAN]))
        time.sleep(0.05)
        self.send(b"\r\nSerial upload aborted\r\nerror 0x%02X\r\n" % code)
        self.menu()

    def upload(self):
        self.send(b"\r\nbegin upload\r\n")
        for _ in range(60):
            self.send(b"C")
            head = self.read(1, self.o.c_interval)
            if head and head[0] in (SOH, CAN):
                break
        else:
            return self.abort(0x01)
        data, number, count = bytearray(), 1, 0
        while True:
            if not head:
                head = self.read(1, 10)
            if not head:
                return self.abort(0x02)
            kind, head = head[0], b""
            if kind == CAN:
                self.log.append("cancelled by sender")
                self.send(b"\r\nSerial upload aborted\r\nerror 0x18\r\n")
                return self.menu()
            if kind == EOT:
                break
            if kind != SOH:
                continue
            frame = self.read(132, 2)
            data_part = frame[2:130]
            if len(frame) != 132 or frame[0] ^ frame[1] != 0xFF \
                    or binascii.crc_hqx(data_part, 0) != struct.unpack(">H", frame[130:])[0]:
                self.send(bytes([NAK]))
                continue
            if frame[0] == (number - 1) & 0xFF and data:
                self.send(bytes([ACK]))
                continue
            if frame[0] != number:
                return self.abort(0x03)
            count += 1
            if self.o.nak_every and count % self.o.nak_every == 0:
                count += 1
                self.send(bytes([NAK]))
                continue
            data += data_part
            number = (number + 1) & 0xFF
            percent = 100 * len(data) // max(self.o.expect, 1)
            if self.o.disconnect_at is not None and percent >= self.o.disconnect_at:
                self.log.append("disconnected")
                raise Gone
            if self.o.reject_at is not None and percent >= self.o.reject_at:
                return self.abort(0x04)
            if data[:4] != struct.pack("<I", 0x03A617EB):
                return self.abort(0x05)
            if self.o.lose_ack and count == self.o.lose_ack:
                continue
            if self.o.noise:
                self.send(b"z")
            self.send(bytes([ACK]))
        self.send(bytes([ACK]))
        if not good(bytes(data)):
            time.sleep(0.05)
            return self.abort(0x06)
        self.image = bytes(data)
        self.log.append("complete")
        self.send(b"\r\nSerial upload complete\r\n")
        self.menu()

    def serve(self):
        try:
            if self.in_app:
                self.app()
                self.menu()
            while True:
                key = self.read(1, 3600)
                if key == b"1":
                    self.upload()
                elif key == b"2":
                    self.log.append("run")
                    if not self.o.boot_fails:
                        self.in_app = True
                        self.app()
                    self.menu()
                elif key == LINES[:1]:
                    self.read(3, 0.5)     # a line marker while in the bootloader: the pulse restarts it
                else:
                    self.menu()
        except (Gone, OSError):
            pass


def good(data):
    """Whole tags up to the end tag, whose CRC32 matches."""
    off = 0
    while off + 12 <= len(data):
        ident, n = struct.unpack_from("<II", data, off)
        if ident == 0xFC0404FC:
            return n == 4 and struct.unpack_from("<I", data, off + 8)[0] == zlib.crc32(data[:off + 8])
        off += 8 + n
    return False


def options(argv):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--device", help="serve on this serial port at 115200 instead of a new pty")
    p.add_argument("--version", default="1.12.00")
    p.add_argument("--app-running", action="store_true", help="start in the application")
    p.add_argument("--no-entry", action="store_true", help="ignore the DTR/RTS entry")
    p.add_argument("--noise", action="store_true")
    p.add_argument("--nak-every", type=int, default=0)
    p.add_argument("--lose-ack", type=int, default=0, help="swallow the ACK of this block")
    p.add_argument("--reject-at", type=int, help="CAN at this percentage")
    p.add_argument("--disconnect-at", type=int, help="close the port at this percentage")
    p.add_argument("--expect", type=int, default=250000, help="image size the percentages refer to")
    p.add_argument("--boot-fails", action="store_true", help="'2' comes back to the menu")
    p.add_argument("--c-interval", type=float, default=1.0)
    return p.parse_args(argv)


def open_pty():
    master, slave = pty.openpty()
    tty.setraw(slave)
    return master, slave


def open_device(path):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    attrs = termios.tcgetattr(fd)
    attrs[2] |= termios.CLOCAL | termios.CREAD
    attrs[4] = attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    return fd


if __name__ == "__main__":
    opts = options(sys.argv[1:])
    if opts.device:
        m = open_device(opts.device)
        print(opts.device, flush=True)
    else:
        m, s = open_pty()
        print(os.ttyname(s), flush=True)
    Sim(m, opts).serve()
