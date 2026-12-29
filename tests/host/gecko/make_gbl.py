#!/usr/bin/env python3
"""Made-up .gbl images for tests (layout: UG489 chapter 2). No publisher's data."""
import json
import struct
import sys
import zlib


def tag(ident, data):
    return struct.pack("<II", ident, len(data)) + data


def build(size=40000, address=0x4000, meta=True, bootloader=False, fw_type="zigbee_ncp", version="7.5.1.0"):
    out = tag(0x03A617EB, struct.pack("<II", 0x03000000, 0))
    body = bytes((i * 29 + i // 253) & 0xFF for i in range(size))
    if bootloader:
        out += tag(0xF50909F5, struct.pack("<II", 0x02040004, 0x08000000) + body)
    else:
        out += tag(0xF40A0AF4, struct.pack("<III", 1, 1, 0) + bytes(16))
        out += tag(0xFD0303FD, struct.pack("<I", address) + body)
    if meta:
        out += tag(0xF60808F6, json.dumps({"baudrate": 115200, "fw_type": fw_type, "ezsp_version": version,
                                           "sdk_version": "4.5.0", "metadata_version": 2}).encode())
    out += struct.pack("<II", 0xFC0404FC, 4)
    out += struct.pack("<I", zlib.crc32(out))
    return out + b"\xff"


if __name__ == "__main__":
    with open(sys.argv[1], "wb") as f:
        f.write(build(int(sys.argv[2]) if len(sys.argv) > 2 else 40000))
