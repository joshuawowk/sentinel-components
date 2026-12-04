#!/usr/bin/env python3
"""Writes scan_vectors.h: the codes test_scan.c draws and reads, as module patterns.

QR codes as rows of '1' (dark) and '0' modules, without the quiet zone; 1D codes as one row of
bar modules. Needs `pip install segno python-barcode`. Run from this folder:
    python3 scan_vectors.py > scan_vectors.h
"""
import barcode
import segno


def qr(name, text):
    m = segno.make_qr(text, error="m").matrix
    rows = ["".join("1" if v else "0" for v in r) for r in m]
    out = [f"/* QR, {len(rows)} x {len(rows)} modules: {text[:40]!r}{'...' if len(text) > 40 else ''} */"]
    out.append(f"static const char *const {name}[] = {{")
    out += [f'    "{r}",' for r in rows]
    out.append("    NULL,\n};")
    return "\n".join(out)


def linear(name, kind, text):
    b = barcode.get(kind, text)
    mods = b.build()[0]
    return f"/* {kind}, {len(mods)} modules: {b.get_fullcode()} */\nstatic const char {name}[] =\n" + "\n".join(
        f'    "{mods[i:i + 64]}"' for i in range(0, len(mods), 64)) + ";"


LONG = "".join(chr(ord("A") + i % 26) for i in range(600))
print("/* Made by scan_vectors.py: do not edit. */")
print("#pragma once")
print("#include <stddef.h>\n")
print(f'#define QR_ASSET_TEXT "SENTINEL-ASSET-0001"')
print(qr("qr_asset", "SENTINEL-ASSET-0001") + "\n")
print(f'#define QR_WIFI_TEXT "WIFI:T:WPA;S:LabNet;P:bench-pass-1;;"')
print(qr("qr_wifi", "WIFI:T:WPA;S:LabNet;P:bench-pass-1;;") + "\n")
print("/* 600 letters A..Z repeating: longer than SCAN_TEXT_MAX */")
print(qr("qr_long", LONG) + "\n")
print('#define C128_TEXT "TAB5-0042"')
print(linear("c128", "code128", "TAB5-0042") + "\n")
print('#define EAN13_TEXT "4006381333931"')
print(linear("ean13", "ean13", "400638133393"))
