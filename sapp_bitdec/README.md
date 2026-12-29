# sapp_bitdec

Decoders for FSK/NRZ bitstream radio protocols, as the CC1101 packet job delivers them
(`sapp_radio`: `srp_cc_packet_t.data` + `.len`). The input is a **bitstream** - bytes plus a bit
count - not the pulse/gap timings that [`sapp_rfdec`](../sapp_rfdec) decodes. Plain C99, no
ESP-IDF, no heap. `tests/host/test_bitdec.c` runs it on a PC. Header: `include/bitdec.h`.

| Protocol | What comes out |
|---|---|
| POCSAG (ITU-R M.584) | 21-bit capcode (RIC), function 0-3, and both the numeric and the 7-bit alphanumeric reading of the message; per-page error-correction counts |

```c
/* Hardware-sync capture: one batch per packet, the sync word already stripped by the radio. The
 * context carries a message that spans packets; flush once at the end of the stream. */
bitdec_pocsag_ctx_t ctx;
bitdec_pocsag_init(&ctx);
bitdec_pocsag_msg_t m[8];
for (/* each packet pkt */) {
    size_t n = bitdec_pocsag_feed(&ctx, pkt.data, (size_t)pkt.len * 8, BITDEC_PRESYNC,
                                  pkt.rssi_x2, pkt.t_ms, NULL, m, 8);
    for (size_t i = 0; i < n; i++) {
        char line[96];
        bitdec_pocsag_format(&m[i], line, sizeof line);   /* "POCSAG 1234567 fn 3 alpha \"CALL 112\"" */
    }
}
size_t last = bitdec_pocsag_flush(&ctx, m, 8);            /* a page still open at stream end */

/* Carrier-sense capture (self-contained, the sync word is in the bytes): the one-shot scans the
 * whole buffer and returns every page it holds. */
bitdec_pocsag_msg_t cs[8];
size_t n = bitdec_pocsag(pkt.data, (size_t)pkt.len * 8, pkt.rssi_x2, pkt.t_ms, NULL, cs, 8);
```

Size `out` (here `m` / `cs`) for the pages one call may complete: once it fills, the remaining
pages from that chunk are dropped.

## Feeding it from the radio

POCSAG is 512/1200/2400 bps 2-FSK, NRZ. Configure the CC1101 packet job (`SRP_T_CC_CONFIG`,
`srp_cc_cfg_t`) for 2-FSK at the chosen rate. The decoder keeps its state in a **caller-owned
context** (`bitdec_pocsag_ctx_t`, no heap). The two capture shapes feed it differently:

- **Hardware sync** on the **low** half of the frame-synchronisation codeword `0x7CD215D8` -
  sync word `0x15D8` for normal polarity, or its complement `0xEA27` for inverted polarity. Use the
  low half, not the high half: syncing on `0x7CD2` would leave `0x15D8` sitting at the start of the
  data where the first codeword must begin. Fixed length of one batch (16 x 32 bits = 64 bytes). The
  chip consumes the sync word, so each packet arrives byte-aligned at its first codeword with no sync
  word in the bytes. Feed each packet with `bitdec_pocsag_feed(..., BITDEC_PRESYNC, ...)`; set
  `opts->inverted` when the chip matched `0xEA27` (the complement of a valid codeword is itself a
  valid codeword, so without this an inverted capture decodes to a clean-looking but wrong page). A
  message that spans the one-batch packets **carries in the context** from one packet to the next.
  Call `bitdec_pocsag_flush()` at the end of the stream to emit a page still open. Flush between
  captures that are **not** known to be consecutive, so a dropped batch is not spliced silently onto
  the next packet's codewords.
  Use a 64-byte fixed length, **not** a `> 255`-byte "infinite" packet: the C5 packet job keeps the
  CC1101 in RX between packets of 255 bytes or fewer (`MCSM1` RXOFF_MODE = stay-in-RX), so after a
  64-byte batch the chip is already hunting for the next `0x15D8` ~16 bit-times later and back-to-
  back batches carry; an infinite-mode packet instead ends with a recalibration that drops bits
  between captures. (Confirmed from the firmware RX loop; not yet measured on the bench.)
- **Carrier sense** (`SRP_CC_SYNC_CS`, no sync word) with a fixed length. The bytes are not
  bit-aligned; use `BITDEC_SCAN` (the one-shot `bitdec_pocsag()` above does this), which does a
  bit-level search for the sync codeword (both FSK polarities when `try_inverted`), reads each
  batch's codewords and follows a message across batch boundaries **within the one capture**. A
  carrier-sense capture is not guaranteed to end on a batch boundary, so each `BITDEC_SCAN` call is
  treated as self-contained: feed a whole capture per call, and a message split across two captures
  is not reassembled (the tail page is reported with `incomplete = true`).

Either mode corrects single-bit errors (BCH(31,21) plus the even-parity bit) and detects two, and
flags a page that ended because the input ran out rather than on an idle/address codeword with
`incomplete`.

## Things to know

- **Receive frequency is the open problem, not this code.** North American paging is 929-932 MHz
  (plus VHF 152-159), European paging about 466 MHz - all outside the CC1101 datasheet bands that
  `srp_cc_freq_ok()` allows, and outside the E07-433M20S front end (425-450.5 MHz). The current
  Sentinel radio cannot tune a real POCSAG channel. This decoder is host-tested and ready for a
  receiver that can; device/app POCSAG work waits on hardware (a bench measurement to justify
  widening the frequency check, or another front end).
- **Character set follows the function bits, loosely.** M.584-2 assigns function 00 to the numeric
  format and 11 (`function == 3`) to alphanumeric; functions 1 and 2 carry no standard format and
  operators may deviate. Both readings are therefore always produced; `function == 3` is exposed as
  `alpha_is_hint`, not a hard switch.
- **FSK polarity is handled but the tone convention is unverified.** M.584-2's POCSAG annex does
  not define which 2-FSK shift is a binary 0, so whether the CC1101's bit mapping matches on-air
  POCSAG is an open bench question - it is possible every real capture comes in inverted. The code
  does not depend on the answer: `BITDEC_SCAN` searches both the sync codeword and its bit-inverse
  (`try_inverted`, default on) and reports `inverted`; `BITDEC_PRESYNC` takes the polarity from
  `opts->inverted` (sync on `0x15D8` normal, `0xEA27` inverted). The convention should be pinned on
  the bench once a real receiver exists.
- **Filter phantom pages on the quality fields.** A POCSAG codeword is only 31 BCH bits, so random
  RF noise decodes into the occasional "page" - in a 200k-packet fuzz, nearly every noise-page had
  `corrected > 0` or `errors > 0`. Treat a page with any of `corrected`, `errors`, `incomplete` or
  `truncated` set as suspect; a clean real page has all four zero/false. `bitdec_pocsag_format`
  appends them as markers (`[corrected 2] [errors 1] [incomplete] [truncated]`) so a phantom does not
  read like a real page in a log.
- **Where the protocol details came from** and what was assumed: [`CLEAN-ROOM.md`](CLEAN-ROOM.md).

## Also here

- `bitcur_*` - a read-only bit cursor (MSB first within each byte).
- `bitdec_manchester()` - a Manchester (IEEE 802.3 bi-phase-L) helper for the TPMS decoders to
  come (differential Manchester is deferred until a profile needs it). Vendor TPMS profiles are not
  in this first version; see `CLEAN-ROOM.md` for why scope is gated on citable sources and real
  captures.
