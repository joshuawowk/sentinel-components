#!/usr/bin/env python3
"""Writes sapp_qrscan/test_codes.h: QR codes of made-up accounts, for the picture tests here and the test build's `qrscan code`.
  python3 tests/host/scan/qr_codes.py > sapp_qrscan/test_codes.h        (needs the Python package qrcode)
"""
import base64
import urllib.parse
import qrcode

def vi(n):
    o = b""
    while n > 127:
        o += bytes([n & 127 | 128])
        n >>= 7
    return o + bytes([n])

def field(k, b): return vi(k << 3 | 2) + vi(len(b)) + b
def num(k, v): return vi(k << 3) + vi(v)

def export(first, n, size, index, ident):
    """A code of Google Authenticator's export with n made-up accounts."""
    m = b""
    for i in range(first, first + n):
        secret = bytes((i * 17 + k * 5) & 255 for k in range(20))
        m += field(1, field(1, secret) + field(2, f"Example {i}:person{i}@example.com".encode()) + field(3, f"Example {i}".encode())
                   + num(4, 1) + num(5, 1) + num(6, 2))
    m += num(2, 1) + num(3, size) + num(4, index) + num(5, ident)
    return "otpauth-migration://offline?data=" + urllib.parse.quote(base64.b64encode(m).decode(), safe="")

CODES = [
    ("one", "otpauth://totp/Example:anna@example.com?secret=JBSWY3DPEHPK3PXP&issuer=Example"),
    ("bob", "otpauth://totp/Shop:bob@example.com?secret=GEZDGNBVGY3TQOJQ&issuer=Shop"),
    ("hotp", "otpauth://hotp/Example:old@example.com?secret=JBSWY3DPEHPK3PXP&counter=1"),
    ("web", "https://example.com/get-the-app"),
    ("ten", export(0, 10, 1, 0, 1234)),
    ("part1", export(0, 10, 3, 0, 77)), ("part2", export(10, 10, 3, 1, 77)), ("part3", export(20, 4, 3, 2, 77)),
    ("full", "".join(chr(33 + i * 7 % 90) for i in range(2953))),      # the fullest QR code there is: version 40, level L
]

print("/* Made by tests/host/scan/qr_codes.py: QR codes of made-up accounts. Rows from the top, four modules a hex digit. */")
print("#pragma once\ntypedef struct {\n    const char *name, *text;\n    int n;                      /* modules a side, without the quiet zone */\n    const char *rows;\n} test_code_t;")
print("static const test_code_t TEST_CODES[] = {")
for name, text in CODES:
    q = qrcode.QRCode(border=0, box_size=1, error_correction=qrcode.constants.ERROR_CORRECT_L)
    q.add_data(qrcode.util.QRData(text.encode(), mode=qrcode.util.MODE_8BIT_BYTE))
    q.make()
    m = q.get_matrix()
    n = len(m)
    hexes = ["".join(f"{int(''.join('1' if x else '0' for x in (r + [False] * 3)[i:i + 4]), 2):x}" for i in range(0, n, 4)) for r in m]
    c = text.replace("\\", "\\\\").replace('"', '\\"').replace("?", "\\?")
    print(f'    {{"{name}",\n     "{c}", {n},')
    for h in hexes:
        print(f'     "{h}"')
    print("    },")
print("};")
