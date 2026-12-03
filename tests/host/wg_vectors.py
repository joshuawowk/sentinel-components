#!/usr/bin/env python3
"""
WireGuard handshake vectors for test_wg_handshake.c, worked out from the WireGuard paper
(section 5.4) with Python's BLAKE2s and HMAC and the cryptography package's X25519 and
ChaCha20-Poly1305: an implementation that shares no code with sapp_wg/wireguard.

    python3 tests/host/wg_vectors.py > tests/host/wg_vectors.h
"""
import hashlib
import hmac
import struct

from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat


def HASH(*parts):
    h = hashlib.blake2s()
    for p in parts:
        h.update(p)
    return h.digest()


def MAC(key, data):
    return hashlib.blake2s(data, key=key, digest_size=16).digest()


def HMAC(key, data):
    return hmac.new(key, data, hashlib.blake2s).digest()


def KDF(n, key, data):
    t0 = HMAC(key, data)
    out, prev = [], b""
    for i in range(1, n + 1):
        prev = HMAC(t0, prev + bytes([i]))
        out.append(prev)
    return out


def AEAD(key, counter, plain, ad):
    return ChaCha20Poly1305(key).encrypt(b"\0" * 4 + struct.pack("<Q", counter), plain, ad)


def clamp(k):
    k = bytearray(k)
    k[0] &= 248
    k[31] = (k[31] & 127) | 64
    return bytes(k)


def PUB(priv):
    return X25519PrivateKey.from_private_bytes(priv).public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)


def DH(priv, pub):
    return X25519PrivateKey.from_private_bytes(priv).exchange(X25519PublicKey.from_public_bytes(pub))


CONSTRUCTION = b"Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s"
IDENTIFIER = b"WireGuard v1 zx2c4 Jason@zx2c4.com"
LABEL_MAC1 = b"mac1----"

# Inputs: fixed, so the C side can be fed the same "random" bytes.
si = clamp(HASH(b"sapp_wg test: initiator static"))
sr = clamp(HASH(b"sapp_wg test: responder static"))
ei_raw = HASH(b"sapp_wg test: initiator ephemeral")    # drawn by the C code, which clamps it
er_raw = HASH(b"sapp_wg test: responder ephemeral")
psk = HASH(b"sapp_wg test: preshared key")
ii, ir = 0x11223344, 0x55667788
ts = struct.pack(">QI", 0x400000000000000A + 1764806400, 123456789)    # TAI64N, 2025-12-04
plain = bytes(range(64))                                                 # a padded packet

ei, er = clamp(ei_raw), clamp(er_raw)
si_pub, sr_pub, ei_pub, er_pub = PUB(si), PUB(sr), PUB(ei), PUB(er)

# 5.4.2 initiator to responder
c = HASH(CONSTRUCTION)
h = HASH(c, IDENTIFIER)
h = HASH(h, sr_pub)
c = KDF(1, c, ei_pub)[0]
h = HASH(h, ei_pub)
c, k = KDF(2, c, DH(ei, sr_pub))
enc_static = AEAD(k, 0, si_pub, h)
h = HASH(h, enc_static)
c, k = KDF(2, c, DH(si, sr_pub))
enc_ts = AEAD(k, 0, ts, h)
h = HASH(h, enc_ts)
msg = struct.pack("<B3xI", 1, ii) + ei_pub + enc_static + enc_ts
init = msg + MAC(HASH(LABEL_MAC1, sr_pub), msg) + b"\0" * 16
assert len(init) == 148

# 5.4.3 responder to initiator
c = KDF(1, c, er_pub)[0]
h = HASH(h, er_pub)
c = KDF(1, c, DH(er, ei_pub))[0]
c = KDF(1, c, DH(er, si_pub))[0]
c, tau, k = KDF(3, c, psk)
h = HASH(h, tau)
enc_empty = AEAD(k, 0, b"", h)
h = HASH(h, enc_empty)
msg = struct.pack("<B3xII", 2, ir, ii) + er_pub + enc_empty
resp = msg + MAC(HASH(LABEL_MAC1, si_pub), msg) + b"\0" * 16
assert len(resp) == 92

# 5.4.5 transport keys; 5.4.6 the initiator's first data message (counter 0)
t_send_i, t_recv_i = KDF(2, c, b"")
data = AEAD(t_send_i, 0, plain, b"")


# Primitives. X25519: RFC 7748 sections 5.2 and 6.1, checked against the cryptography package.
RFC7748 = [
    ("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
     "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c",
     "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"),
    # the u-coordinate's top bit is set: RFC 7748 says to ignore it
    ("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
     "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493",
     "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957"),
    # Alice and Bob
    ("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a",
     "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
     "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"),
]
for k, u, out in RFC7748:
    assert DH(bytes.fromhex(k), bytes.fromhex(u)).hex() == out
ALICE = bytes.fromhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a")
ALICE_PUB = bytes.fromhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a")
assert PUB(ALICE) == ALICE_PUB
X1000 = bytes.fromhex("684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51")
kk = uu = bytes([9]) + bytes(31)
for _ in range(1000):
    kk, uu = DH(kk, uu), kk
assert kk == X1000

# ChaCha20-Poly1305 the WireGuard way (64-bit counter as the nonce), BLAKE2s (RFC 7693's "abc").
aead_key = HASH(b"sapp_wg test: aead key")
aead_ad = b"additional data"
aead_plain = bytes((i * 7) & 255 for i in range(50))
aead_ctr = 0x0102030405060708
aead_out = AEAD(aead_key, aead_ctr, aead_plain, aead_ad)
assert hashlib.blake2s(b"abc").hexdigest() == "508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982"


def hchacha20(key, nonce16):
    def rotl(v, n):
        return ((v << n) | (v >> (32 - n))) & 0xFFFFFFFF

    def qr(s, a, b, c, d):
        s[a] = (s[a] + s[b]) & 0xFFFFFFFF; s[d] = rotl(s[d] ^ s[a], 16)
        s[c] = (s[c] + s[d]) & 0xFFFFFFFF; s[b] = rotl(s[b] ^ s[c], 12)
        s[a] = (s[a] + s[b]) & 0xFFFFFFFF; s[d] = rotl(s[d] ^ s[a], 8)
        s[c] = (s[c] + s[d]) & 0xFFFFFFFF; s[b] = rotl(s[b] ^ s[c], 7)

    s = list(struct.unpack("<4I", b"expand 32-byte k") + struct.unpack("<8I", key) + struct.unpack("<4I", nonce16))
    for _ in range(10):
        qr(s, 0, 4, 8, 12); qr(s, 1, 5, 9, 13); qr(s, 2, 6, 10, 14); qr(s, 3, 7, 11, 15)
        qr(s, 0, 5, 10, 15); qr(s, 1, 6, 11, 12); qr(s, 2, 7, 8, 13); qr(s, 3, 4, 9, 14)
    return struct.pack("<8I", *(s[0:4] + s[12:16]))


# XChaCha20-Poly1305 (the cookie reply): HChaCha20 subkey, then ChaCha20-Poly1305.
xaead_nonce = HASH(b"sapp_wg test: xaead nonce")[:24]
xaead_out = ChaCha20Poly1305(hchacha20(aead_key, xaead_nonce[:16])).encrypt(
    b"\0" * 4 + xaead_nonce[16:], aead_plain[:16], aead_ad)


def arr(name, b):
    rows = [", ".join(f"0x{x:02x}" for x in b[i:i + 12]) for i in range(0, len(b), 12)]
    return f"static const uint8_t {name}[{len(b)}] = {{\n    " + ",\n    ".join(rows) + "\n};\n"


print("/* Generated by wg_vectors.py from the WireGuard paper with Python's own crypto; do not edit. */")
print("#pragma once\n#include <stdint.h>\n")
print(f"#define WGV_II 0x{ii:08x}u\n#define WGV_IR 0x{ir:08x}u\n")
print(f"#define WGV_AEAD_CTR 0x{aead_ctr:016x}ull\n")
for name, b in [("WGV_SI", si), ("WGV_SI_PUB", si_pub), ("WGV_SR", sr), ("WGV_SR_PUB", sr_pub),
                ("WGV_EI_RAW", ei_raw), ("WGV_ER_RAW", er_raw), ("WGV_PSK", psk), ("WGV_TS", ts),
                ("WGV_INIT", init), ("WGV_RESP", resp), ("WGV_T_SEND_I", t_send_i),
                ("WGV_T_RECV_I", t_recv_i), ("WGV_PLAIN", plain), ("WGV_DATA", data),
                ("WGV_ALICE", ALICE), ("WGV_ALICE_PUB", ALICE_PUB), ("WGV_X1000", X1000),
                ("WGV_AEAD_KEY", aead_key), ("WGV_AEAD_AD", aead_ad), ("WGV_AEAD_PLAIN", aead_plain),
                ("WGV_AEAD_OUT", aead_out), ("WGV_XAEAD_NONCE", xaead_nonce), ("WGV_XAEAD_OUT", xaead_out)] + [
                (f"WGV_X25519_{i}_{n}", bytes.fromhex(v)) for i, row in enumerate(RFC7748)
                for n, v in zip(("K", "U", "OUT"), row)]:
    print(arr(name, b))
