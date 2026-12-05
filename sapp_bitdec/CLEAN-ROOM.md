# Clean-room record for sapp_bitdec

`bitdec.c` was written from prior knowledge of the published POCSAG paging format (ITU-R
Recommendation M.584) and from standard coding theory for the BCH(31,21) code - not transcribed
from any document. Afterward, in this session, the codeword layout and the numeric character table
were checked against the public descriptions listed below; that check corrected the 0xE/0xF glyphs
(see the assumptions). This file lists what each part rests on and what is an assumption.

**No forbidden source was consulted.** No code, repository, code page, issue or wiki of rtl_433,
multimon-ng, PDW, gr-pocsag / gr-mixalot, POCSAG decoders in Flipper Zero firmware, or any other
GPL or LGPL decoder was opened, read or searched for, and none was used to check a detail. The
POCSAG decoder here was not derived from any existing decoder's source.

The repository is dual-licensed (`../LICENSING.md`, with the contributor terms in `../CLA.md`);
this component follows the same terms.

## Sources

### POCSAG - ITU-R Recommendation M.584
The Recommendation is **ITU-R M.584-2 (1997), "Codes and formats for radio paging"** (catalogue
page <https://www.itu.int/rec/R-REC-M.584/en>, read 2026-12-05 for the title and edition only; that
page offered no free PDF of the text, so the Recommendation itself was not read). The POCSAG
protocol it standardises was checked against this public, non-GPL copy of the specification, which
was read in this session:

- **"Specification for a standard Code Format for use in Wide Area Radiopaging Systems"** (the
  POCSAG specification; the page does not itself cite M.584), copy hosted at The Fringe -
  <http://fringe.davesource.com/Fringe/Hacking/Phreaking/Pagers/POCSAG_Format.html>, read
  2026-12-05. Section 3.3/3.4 give the codeword layout, the synchronisation and idle codewords and
  the BCH generator; Table 1 "Numeric-only Character set" (section 4.1) gives the numeric table.

A web search also surfaced the Pager Handbook for the Radio Amateur (W0XI) and the Wikipedia POCSAG
article; those were seen only as search results, not fetched, and the Wikipedia article is noted
below only because it renders the two bracket glyphs the other way. No decoder source was read;
the spec copy is a prose/table description of the format, not code. The facts used:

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
  are rendered `*  U  (space)  -  ]  [` (indices 10..15). Table 1 of the specification copy read
  this session (section 4.1) lists 0xA as "Spare", 0xB as "U (urgency indicator)", 0xC as "Space",
  0xD as "Hyphen", 0xE as `]` and 0xF as `[`. 0xA is rendered `*` here (a common display
  convention; the standard only labels it "Spare"). The bracket direction varies by source: the
  Wikipedia POCSAG article (not read in full, seen only as a search result) shows `)` and `(`
  instead. The exact glyphs - above all the spare at 0xA and the bracket direction - should be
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
