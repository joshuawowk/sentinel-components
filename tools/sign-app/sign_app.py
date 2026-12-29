#!/usr/bin/env python3
"""Sign Sentinel app images, so a Tab5 can tell a published app from a changed file.

  sign_app.py sign IMAGE... --key PRIVATE.pem
        append a signature to each app image, in place; an existing signature is replaced.
  sign_app.py verify IMAGE... (--key PRIVATE.pem | --public PUBLIC.pem ...)
        check each signed image against the public key(s) given (or the private key's own).
  sign_app.py keyid (--key PRIVATE.pem | --public PUBLIC.pem)
        print a key's id, as the launcher and the trailer name it.
  sign_app.py selftest
        sign and check a made-up image with a throwaway key.

The signature is the 132-byte trailer the Sentinel launcher reads (the same layout as the
launcher's own tools/sign.py), right after the image:

  0   8  "SNTLSIG1"
  8   4  image length (the trailer starts there), little-endian
  12  32 SHA-256 of the image
  44  8  key id: the first 8 bytes of SHA-256 of the public key's uncompressed point
  52  1  length of the signature
  53  72 ECDSA P-256 signature of that SHA-256, DER, zero-padded
  125 3  zero
  128 4  CRC-32 (zlib) of bytes 0..127

The launcher measures an ESP-IDF image from its own headers, never writes the trailer to
flash, and looks for it exactly where the image ends; so only a bare app image (the build's
<project>.bin, not a merged image) can be signed, and the file must end where the image does.

Needs only Python 3 and the openssl command, so it runs on any CI runner without pip.
"""
import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import zlib

MAGIC = b"SNTLSIG1"
TRAILER = 132
SIG_MAX = 72
ESP_MAGIC = 0xE9
HEADER_LEN = 24


def die(msg):
    sys.exit(f"error: {msg}")


def openssl(*args, data=None):
    try:
        r = subprocess.run(["openssl", *args], input=data, capture_output=True, check=False)
    except FileNotFoundError:
        die("needs the openssl command")
    return r


def image_length(data):
    """Length of the ESP-IDF image at the start of `data`, measured from its headers as the
    launcher does (segments, padding so the checksum ends a 16-byte block, the appended
    SHA-256 when the header says so). None when it is not an image or it is cut short."""
    if len(data) < HEADER_LEN or data[0] != ESP_MAGIC:
        return None
    count = data[1]
    if count == 0 or count > 16:
        return None
    pos = HEADER_LEN
    for _ in range(count):
        if pos + 8 > len(data):
            return None
        seg_len, = struct.unpack_from("<I", data, pos + 4)
        pos += 8 + seg_len
        if pos > len(data):
            return None
    pos += 16 - pos % 16
    if data[23] == 1:
        pos += 32
    return pos if pos <= len(data) else None


def split(data):
    """(image bytes, trailer fields or None). A trailer counts only when it is whole, its CRC is
    right and it starts where it says the image ends."""
    if len(data) > TRAILER and data[-TRAILER:-TRAILER + 8] == MAGIC:
        t = data[-TRAILER:]
        if zlib.crc32(t[:128]) & 0xFFFFFFFF == struct.unpack_from("<I", t, 128)[0]:
            n, = struct.unpack_from("<I", t, 8)
            siglen = t[52]
            if n == len(data) - TRAILER and 0 < siglen <= SIG_MAX:
                return data[:-TRAILER], {"sha256": t[12:44], "key_id": t[44:52], "sig": t[53:53 + siglen]}
    return data, None


def public_der(key_path, private):
    args = ["pkey", "-in", key_path, "-pubout", "-outform", "DER"] if private else \
           ["pkey", "-pubin", "-in", key_path, "-outform", "DER"]
    r = openssl(*args)
    if r.returncode != 0:
        die(f"{key_path}: not a readable {'private' if private else 'public'} key: {r.stderr.decode().strip()}")
    return r.stdout


def key_id(key_path, private):
    """First 8 bytes of SHA-256 of the P-256 key's uncompressed point (the last 65 bytes of its
    SubjectPublicKeyInfo)."""
    der = public_der(key_path, private)
    point = der[-65:]
    if len(der) != 91 or point[0] != 0x04:
        die(f"{key_path}: not an ECDSA P-256 key")
    return hashlib.sha256(point).digest()[:8]


def public_pem_file(key_path, workdir):
    out = os.path.join(workdir, "public.pem")
    r = openssl("pkey", "-in", key_path, "-pubout", "-out", out)
    if r.returncode != 0:
        die(f"{key_path}: not a readable private key")
    return out


def trailer(image, key_path, kid):
    digest = hashlib.sha256(image).digest()
    r = openssl("dgst", "-sha256", "-sign", key_path, data=image)
    if r.returncode != 0:
        die(f"signing failed: {r.stderr.decode().strip()}")
    sig = r.stdout
    if not 0 < len(sig) <= SIG_MAX:
        die(f"signature is {len(sig)} bytes, not up to {SIG_MAX}")
    t = MAGIC + struct.pack("<I", len(image)) + digest + kid + bytes([len(sig)])
    t += sig.ljust(SIG_MAX, b"\0") + b"\0" * 3
    return t + struct.pack("<I", zlib.crc32(t) & 0xFFFFFFFF)


def check(path, keys, workdir):
    """0 when `path` is signed with one of `keys` [(id, public pem path)] and unchanged since."""
    with open(path, "rb") as f:
        image, t = split(f.read())
    if not t:
        print(f"{path}: not signed")
        return 2
    match = next((p for k, p in keys if k == t["key_id"]), None)
    if match is None:
        print(f"{path}: signed by key {t['key_id'].hex()}, not by {', '.join(k.hex() for k, _ in keys)}")
        return 1
    if hashlib.sha256(image).digest() != t["sha256"]:
        print(f"{path}: the image was changed after it was signed")
        return 1
    sig = os.path.join(workdir, "sig.der")
    with open(sig, "wb") as f:
        f.write(t["sig"])
    r = openssl("dgst", "-sha256", "-verify", match, "-signature", sig, data=image)
    if r.returncode != 0:
        print(f"{path}: the signature does not match")
        return 1
    print(f"{path}: signed by key {t['key_id'].hex()}, valid")
    return 0


def cmd_sign(a):
    kid = key_id(a.key, private=True)
    for path in a.images:
        with open(path, "rb") as f:
            image, old = split(f.read())
        n = image_length(image)
        if n is None:
            die(f"{path}: not an ESP-IDF app image (a merged image cannot be signed; sign the app's own .bin)")
        if n != len(image):
            die(f"{path}: the file is {len(image)} bytes but its image is {n}; the launcher would not find the trailer")
        with open(path, "wb") as f:
            f.write(image + trailer(image, a.key, kid))
        print(f"{path}: signed ({len(image)} bytes, key {kid.hex()})" + (", replacing an earlier signature" if old else ""))


def keys_from(a, workdir):
    if a.key:
        return [(key_id(a.key, private=True), public_pem_file(a.key, workdir))]
    if a.public:
        return [(key_id(p, private=False), p) for p in a.public]
    die("give --key or --public")


def cmd_verify(a):
    with tempfile.TemporaryDirectory() as d:
        keys = keys_from(a, d)
        worst = max(check(p, keys, d) for p in a.images)
    sys.exit(worst)


def cmd_keyid(a):
    with tempfile.TemporaryDirectory() as d:
        print(keys_from(a, d)[0][0].hex())


def fake_image():
    """A small, well-formed ESP image: two segments, checksum padding, appended SHA-256."""
    hdr = bytearray(HEADER_LEN)
    hdr[0], hdr[1], hdr[23] = ESP_MAGIC, 2, 1
    body = bytes(hdr)
    for size in (100, 37):
        body += struct.pack("<II", 0x40000000, size) + os.urandom(size)
    body += b"\0" * (16 - len(body) % 16)
    return body + hashlib.sha256(body).digest()


def cmd_selftest(_a):
    with tempfile.TemporaryDirectory() as d:
        key, other = os.path.join(d, "k.pem"), os.path.join(d, "o.pem")
        for k in (key, other):
            if openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", k).returncode:
                die("openssl could not make a P-256 key")
        img = os.path.join(d, "app.bin")
        plain = fake_image()
        assert image_length(plain) == len(plain), "image length"
        with open(img, "wb") as f:
            f.write(plain)
        quiet = argparse.Namespace(key=key, public=None, images=[img])
        cmd_sign(quiet)
        cmd_sign(quiet)                                       # re-signing replaces, never stacks
        data = open(img, "rb").read()
        assert len(data) == len(plain) + TRAILER and split(data)[0] == plain, "trailer"
        assert image_length(data) == len(plain), "the launcher's measure ignores the trailer"
        keys = [(key_id(key, True), public_pem_file(key, d))]
        assert check(img, keys, d) == 0, "valid signature"
        okeys = [(key_id(other, True), os.path.join(d, "o.pub"))]
        openssl("pkey", "-in", other, "-pubout", "-out", okeys[0][1])
        assert check(img, okeys, d) == 1, "another key"
        bad = bytearray(data)
        bad[HEADER_LEN + 20] ^= 1
        open(img, "wb").write(bytes(bad))
        assert check(img, keys, d) == 1, "changed after signing"
        open(img, "wb").write(plain)
        assert check(img, keys, d) == 2, "not signed"
        open(img, "wb").write(plain + b"\0" * 16)
        try:
            cmd_sign(quiet)
            raise AssertionError("a file longer than its image was signed")
        except SystemExit:
            pass
    print("selftest: ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("sign", help="sign app images in place")
    p.add_argument("images", nargs="+")
    p.add_argument("--key", required=True, help="the private key (PEM)")
    p.set_defaults(fn=cmd_sign)
    p = sub.add_parser("verify", help="check signed app images")
    p.add_argument("images", nargs="+")
    p.add_argument("--key", help="check against this private key's public half")
    p.add_argument("--public", action="append", help="check against this public key (repeatable)")
    p.set_defaults(fn=cmd_verify)
    p = sub.add_parser("keyid", help="print a key's id")
    p.add_argument("--key")
    p.add_argument("--public", action="append")
    p.set_defaults(fn=cmd_keyid)
    p = sub.add_parser("selftest", help="sign and check a made-up image")
    p.set_defaults(fn=cmd_selftest)
    a = ap.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
