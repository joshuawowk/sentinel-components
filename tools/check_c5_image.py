#!/usr/bin/env python3
"""Check that a merged ESP32-C5 image has the layout the launcher's C5 firmware manager (c5fw) accepts.

    tools/check_c5_image.py IMAGE.bin [IMAGE.bin ...]

The image is written at flash offset 0 and must hold: 0xFF before 0x2000; the second-stage bootloader
at 0x2000 (magic 0xE9) built for the ESP32-C5 (chip id 0x0017 at 0x200C); a partition table at 0x8000
(AA 50); an app image at 0x10000 (0xE9) that the table lists as an app partition. These are the rules
of c5img_check() in the launcher's sentinel_core (c5img.c) plus the 0xFF and app checks. Exit status
0 when every image passes. A bare app .bin (no bootloader or table) fails.
"""
import struct
import sys

BOOT_AT, PT_AT, APP_AT, CHIP_C5 = 0x2000, 0x8000, 0x10000, 0x0017


def check(path):
    problems = []
    with open(path, "rb") as f:
        data = f.read(APP_AT + 16)
        f.seek(0, 2)
        size = f.tell()
    if size < APP_AT + 16:
        return ["only %d bytes: shorter than the app at 0x10000" % size]
    if any(b != 0xFF for b in data[:BOOT_AT]):
        problems.append("bytes before 0x2000 are not all 0xFF")
    if data[BOOT_AT] != 0xE9:
        problems.append("no bootloader image (0xE9) at 0x2000, found 0x%02X" % data[BOOT_AT])
    else:
        chip = struct.unpack_from("<H", data, BOOT_AT + 12)[0]
        if chip != CHIP_C5:
            problems.append("chip id 0x%04X at 0x200C, want 0x%04X (ESP32-C5)" % (chip, CHIP_C5))
    if data[PT_AT:PT_AT + 2] != b"\xAA\x50":
        problems.append("no partition table (AA 50) at 0x8000")
    else:
        with open(path, "rb") as f:
            f.seek(PT_AT)
            table = f.read(0xC00)
        apps = []
        for at in range(0, len(table) - 31, 32):
            row = table[at:at + 32]
            if row[0:2] != b"\xAA\x50":
                break
            ptype, _sub, off, length = struct.unpack_from("<BBII", row, 2)
            if ptype == 0:
                apps.append((off, length))
        if (APP_AT, ) not in [(a[0],) for a in apps]:
            problems.append("no app partition at 0x10000 in the table (apps: %s)" % ", ".join("0x%X" % a[0] for a in apps))
        for off, length in apps:
            if off + length > size and off == APP_AT and size > off + length:
                problems.append("app partition runs past the image")
    if data[APP_AT] != 0xE9:
        problems.append("no app image (0xE9) at 0x10000, found 0x%02X" % data[APP_AT])
    return problems


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    bad = 0
    for path in argv[1:]:
        problems = check(path)
        print("%s: %s" % (path, "ok" if not problems else "FAIL"))
        for p in problems:
            print("  " + p)
        bad += bool(problems)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
