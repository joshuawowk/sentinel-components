# Clean-room record for sapp_bitdec

`bitdec.c` was written from the published structure of the POCSAG paging code (ITU-R
Recommendation M.584) and from standard coding theory for the BCH(31,21) code, and from the task
brief. This file lists what each part rests on and what is an assumption.

**No forbidden source was consulted.** No code, repository, code page, issue or wiki of rtl_433,
multimon-ng, PDW, gr-pocsag / gr-mixalot, POCSAG decoders in Flipper Zero firmware, or any other
GPL or LGPL decoder was opened, read or searched for, and none was used to check a detail. The
POCSAG decoder here was not derived from any existing decoder's source.

The repository is dual-licensed (`../LICENSING.md`, with the contributor terms in `../CLA.md`);
this component follows the same terms.

## Sources

### POCSAG - ITU-R Recommendation M.584 ("Radiopaging Code No. 1", formerly CCIR Recommendation 584)
The ITU-R text itself is paywalled and was not fetched. The code structure was taken from these
public, non-GPL descriptions of the standard, which agree on the frame format, the codeword
layout, the synchronisation and idle codewords, and the BCH/parity scheme:

- **Pager Handbook for the Radio Amateur**, Philip N. Anderson (W0XI) -
  <https://www.qsl.net/n9zia/wireless/pager/Pager_Handbook_for_the_Radio_Amateur.pdf> - the frame
  and codeword layout and the numeric character table.
- **"The POCSAG Recommendation"** (a copy of the standard's own tables), The Fringe -
  <http://fringe.davesource.com/Fringe/Hacking/Phreaking/Pagers/POCSAG_Format.html> - the codeword
  bit layout and the numeric character table.
- **Wikipedia, "POCSAG"** - <https://en.wikipedia.org/wiki/POCSAG> - consulted only for the
  bracket-glyph variance noted below.

No decoder source was read; these are prose/table descriptions of the format, not code. The facts
used:

- A transmission is a preamble of alternating bits followed by one or more **batches**. Each batch
  is a 32-bit **frame-synchronisation codeword** `0x7CD215D8`, then 8 frames of 2 codewords each
  (16 codewords, 512 bits).
- A **codeword** is 32 bits, sent most significant bit first: bit 31 is the flag (0 = address,
  1 = message). Bit 31 together with bits 30..11 are the **21 BCH message bits** (the flag plus 20
  content bits); bits 10..1 are the 10 **BCH(31,21)** check bits; bit 0 is an **even-parity** bit
  over all 32 bits.
- The **idle codeword** is `0x7A89C197`.
- An **address codeword** carries 18 address bits (bits 30..13) and 2 function bits (bits 12..11).
  The receiver's full 21-bit capcode (RIC) is those 18 bits with the 3-bit **frame number** (0..7,
  the position of the codeword within its batch) as the low bits: `ric = (addr18 << 3) | frame`.
- A **message** follows its address codeword in the message codewords (flag = 1) until the next
  address codeword, an idle codeword, or a break in the batch stream. A long message continues
  across the following batches' synchronisation codewords.
- **Numeric** messages pack 5 BCD-style digits per codeword (4 bits each), each group sent least
  significant bit first. **Alphanumeric** messages are a stream of 7-bit characters, each sent
  least significant bit first, packed across the 20-bit message fields.

### BCH(31,21) - standard coding theory
- Generator polynomial g(x) = x^10 + x^9 + x^8 + x^6 + x^5 + x^3 + 1 = `0x769`, the standard
  POCSAG BCH(31,21,5) generator. The decoder reduces the 31-bit word modulo g to a 10-bit
  syndrome, corrects a single-bit error by matching the syndrome to one bit position, then
  requires even parity over the whole codeword; this corrects one error and detects two.
- The generator and the single-error-correct / double-error-detect scheme are textbook; no
  decoder implementation was referenced for them.

## Assumptions and choices (the places to check against a real capture)

- **Numeric overflow characters (values 10-15).** Digits 0-9 are certain. The six overflow values
  are rendered `*  U  (space)  -  ]  [` (indices 10..15). The sources above agree that 0xA is a
  spare (rendered `*` here, a common display convention), 0xB is `U` (urgency), 0xC is space and
  0xD is hyphen. The two bracket glyphs differ by source: the Pager Handbook and the Fringe copy of
  the standard's table give 0xE = `]` and 0xF = `[`, used here; Wikipedia instead shows `)` and
  `(`. The exact glyphs - above all the spare at 0xA and the bracket direction - should still be
  confirmed against the ITU-R text or a real capture. `tests/host/test_bitdec.c` only checks that
  encode and decode agree, not that this mapping is the one on the air.
- **Numeric vs. alphanumeric is not signalled** by POCSAG. Both readings are always produced. The
  decoder marks `alpha_is_hint` when the function bits are 3, the usual convention; the caller
  chooses. Neither reading is suppressed.
- **Alphanumeric termination.** A 7-bit character of 0x00 (NUL padding) or 0x04 (End Of
  Transmission) ends the alphanumeric reading; other non-printable characters render as `.`.
- **Bad codewords.** A codeword that is not correctable to a valid BCH codeword with even parity
  ends the current page (its content up to that point is kept, with `errors` incremented). This is
  a choice for robustness, not a rule from the standard.
- **FSK polarity.** 2-FSK can be received with the two tones swapped, inverting every bit. The
  decoder also searches for the bit-inverse of the synchronisation codeword (`~0x7CD215D8`) and
  inverts that batch's codewords; `inverted` reports when it did.
- **Message length cap.** A page's message is decoded up to `BITDEC_POCSAG_TEXT_MAX` (80)
  characters of each reading; a longer message sets `truncated`.

## Not yet built

- **TPMS.** The Manchester helper (`bitdec_manchester`, IEEE 802.3 bi-phase-L) is here as the
  shared foundation, but no tyre-pressure vendor profile is included. Differential Manchester is
  deliberately left out for now: it will be added, with its own tests, when a TPMS profile needs
  it, rather than shipped untested. A profile will be added only when `CLEAN-ROOM.md` can name a
  non-GPL source for it (an FCC filing, a vendor datasheet, or an own capture) and a real capture
  confirms it, starting with 315 MHz FSK/Manchester sensors.
- **CRC helpers** for TPMS framing are deferred to that work.
