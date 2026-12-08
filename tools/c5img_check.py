#!/usr/bin/env python3
"""Check that a file is a whole-flash ESP32-C5 image the launcher's companion radio firmware
manager (c5fw, sentinel-bootloader) accepts, and that its layout is the one firmware/c5_thread_rcp
builds.

    c5img_check.py IMAGE [IMAGE ...]     check each image; exit 1 if any fails
    c5img_check.py selftest              check the checker against made-up good and bad images

The checks repeat c5img_check() and c5_regions() in sentinel-bootloader's
firmware/components/sentinel_core/src/c5img.c (the checks, not the code):

  - bytes 0 to 0x2000 are 0xFF (what idf.py merge-bin leaves before the second-stage bootloader);
  - 0xE9 at 0x2000 (the bootloader's image header) and chip id 0x0017 (ESP32-C5) at 0x200C;
  - the partition table at 0x8000 starts with the entry magic AA 50, and its entries end in the
    MD5 row or an empty entry;
  - an app partition (type 0x00, factory) at 0x10000 that fits in the file, 0xE9 at its start, and
    an app no bigger than the partition;
  - the file is no bigger than 16 MB (the launcher's cap).

Standard library only.
"""
import struct
import sys

BOOT_AT = 0x2000
PT_AT = 0x8000
HEAD_LEN = PT_AT + 0xC00      # the bytes the launcher reads
IMG_MAX = 16 << 20
CHIP_ESP32C5 = 0x0017
APP_AT = 0x10000
IMG_MAGIC = 0xE9


def partitions(data):
    """The entries of the partition table at 0x8000: (type, subtype, offset, size, label)."""
    out = []
    for at in range(PT_AT, HEAD_LEN - 31, 32):
        e = data[at:at + 32]
        if len(e) < 32 or e[0] != 0xAA or e[1] != 0x50:
            break             # the MD5 row (EB EB) or an empty entry
        typ, sub, off, size = struct.unpack_from("<BBII", e, 2)
        out.append((typ, sub, off, size, e[12:28].split(b"\0")[0].decode("ascii", "replace")))
    return out


def check(data):
    """The list of problems with the image, empty when it passes; and a one-line description."""
    bad = []
    n = len(data)
    if n < HEAD_LEN:
        return [f"{n} bytes: shorter than the {HEAD_LEN:#x} bytes the launcher reads"], ""
    if n > IMG_MAX:
        bad.append(f"{n} bytes: over the 16 MB cap")
    if any(b != 0xFF for b in data[:BOOT_AT]):
        bad.append("bytes before 0x2000 are not all 0xFF")
    if data[BOOT_AT] != IMG_MAGIC:
        bad.append(f"no 0xE9 at {BOOT_AT:#x} (got {data[BOOT_AT]:#04x})")
    chip = data[BOOT_AT + 12] | (data[BOOT_AT + 13] << 8)
    if chip != CHIP_ESP32C5:
        bad.append(f"chip id {chip:#06x} at {BOOT_AT + 12:#x}, want {CHIP_ESP32C5:#06x} (ESP32-C5)")
    if data[PT_AT] != 0xAA or data[PT_AT + 1] != 0x50:
        bad.append(f"no partition table magic AA50 at {PT_AT:#x}")
        return bad, ""
    app = [p for p in partitions(data) if p[0] == 0x00 and p[1] == 0x00]
    desc = ""
    if not app:
        bad.append("no factory app partition in the table")
    else:
        typ, sub, off, size, label = app[0]
        if off != APP_AT:
            bad.append(f"factory app at {off:#x}, want {APP_AT:#x}")
        elif off >= n:
            bad.append("factory app starts past the end of the file")
        else:
            app_len = n - off
            desc = f"app {app_len} bytes of a {size}-byte partition"
            if data[off] != IMG_MAGIC:
                bad.append(f"no 0xE9 at the app ({off:#x}, got {data[off]:#04x})")
            if app_len > size:
                bad.append(f"app {app_len} bytes does not fit its {size}-byte partition")
    return bad, desc


def report(path):
    with open(path, "rb") as f:
        data = f.read()
    bad, desc = check(data)
    name = path.rsplit("/", 1)[-1]
    if bad:
        for b in bad:
            print(f"FAIL {name}: {b}")
        return False
    print(f"ok   {name}: {len(data)} bytes ({desc}); 0xFF before 0x2000, 0xE9 at 0x2000, "
          f"chip id 0x0017 at 0x200C, AA50 at 0x8000, factory app at 0x10000, under 16 MB")
    return True


def fake_image(app_len=0x4000, chip=CHIP_ESP32C5, app_at=APP_AT, part_size=0x100000):
    """A made-up whole-flash image with the layout of firmware/c5_thread_rcp."""
    img = bytearray(b"\xff" * (app_at + app_len))
    img[BOOT_AT:BOOT_AT + 16] = bytes([IMG_MAGIC, 3, 2, 0x20]) + bytes(8) + struct.pack("<H", chip) + bytes(2)
    entries = [(1, 2, 0x9000, 0x6000, b"nvs"), (1, 1, 0xF000, 0x1000, b"phy_init"),
               (0, 0, app_at, part_size, b"factory")]
    for i, (typ, sub, off, size, label) in enumerate(entries):
        img[PT_AT + 32 * i:PT_AT + 32 * i + 32] = (b"\xaa\x50" + struct.pack("<BBII", typ, sub, off, size)
                                                    + label.ljust(16, b"\0") + bytes(4))
    img[PT_AT + 96:PT_AT + 128] = b"\xeb\xeb" + b"\xff" * 14 + bytes(16)       # the MD5 row
    img[app_at] = IMG_MAGIC
    return img


def selftest():
    def mutate(f):
        img = fake_image()
        f(img)
        return img

    good = [("good", fake_image())]
    bads = [
        ("not 0xFF before the bootloader", mutate(lambda i: i.__setitem__(0x10, 0))),
        ("no 0xE9 at 0x2000", mutate(lambda i: i.__setitem__(BOOT_AT, 0))),
        ("ESP32-C6 chip id", fake_image(chip=0x000D)),
        ("no partition table", mutate(lambda i: i.__setitem__(PT_AT, 0xFF))),
        ("no 0xE9 at the app", mutate(lambda i: i.__setitem__(APP_AT, 0))),
        ("app at 0x20000", fake_image(app_at=0x20000)),
        ("app bigger than its partition", fake_image(app_len=0x2000, part_size=0x1000)),
        ("truncated", fake_image()[:0x4000]),
        ("over 16 MB", fake_image(app_len=IMG_MAX)),
    ]
    ok = True
    for name, img in good:
        problems, _ = check(bytes(img))
        if problems:
            print(f"selftest: {name} image rejected: {problems}")
            ok = False
    for name, img in bads:
        problems, _ = check(bytes(img))
        if not problems:
            print(f"selftest: '{name}' image accepted")
            ok = False
    print("selftest: ok" if ok else "selftest: FAILED")
    return ok


def main(argv):
    if len(argv) == 2 and argv[1] == "selftest":
        return 0 if selftest() else 1
    if len(argv) < 2 or argv[1] in ("-h", "--help"):
        print(__doc__)
        return 2
    results = [report(p) for p in argv[1:]]
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
