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
The primary source is **ITU-R Recommendation M.584-2 (1997), "Codes and formats for radio paging"**,
which the ITU publishes as a **free** download (edition page
<https://www.itu.int/rec/R-REC-M.584-2-199711-I/en>, PDF
<https://www.itu.int/dms_pubrec/itu-r/rec/m/R-REC-M.584-2-199711-I!!PDF-E.pdf>). It was fetched and
read (via `pdftotext`, and the character-set table also opened as the PDF image of page 5) on
2026-12-05, after the decoder had been written, to check it. POCSAG is Annex 1 of that
Recommendation - headed "ANNEX I" and titled "Radio-paging code No. 1"; its section 1 adds "This
code is sometimes referred to as POCSAG". These clause numbers are that annex's and were read, not
guessed:

- **§1.4 "Codeword Generation (31: 21 BCH + Parity)"**: 21 information bits (polynomial terms x^30
  down to x^10) divided, modulo-2, by the generating polynomial `x^10 + x^9 + x^8 + x^6 + x^5 + x^3 +
  1`; the 10 check bits are the remainder's x^9..x^0 terms; a 32nd bit is added for even parity over
  the whole codeword.
- **§1.2 "Batch structure"**: a synchronisation codeword then 8 frames of 2 codewords; a pager is
  allocated to one of the 8 frames by the 3 LSBs of its 21-bit identity (000 = frame 0, 111 = frame
  7). §1.2 also states "message termination is indicated by the next address codeword or idle
  codeword" and that the last codeword in any transmission should be an idle codeword.
- **§1.3.2 / §1.3.3 / §1.3.4 (address / message / idle codewords)**: an address codeword's flag
  (bit 1) is always 0 and a message codeword's is 1; an address carries 18 identity bits (bits 2-19)
  and 2 function bits (bits 20-21) that "select the required address from the four assigned to the
  pager"; a message codeword carries 20 message bits (bits 2-21).
- **§2.1 "Numeric-only" / §2.2 "Alpha-numeric or general data" formats**: the address that
  introduces a numeric message has its **function bits set to 00**, an alphanumeric message **11**;
  numeric is 4-bit groups (Table 3) and alphanumeric is International Alphabet No. 5 (ISO 646, 7 bits
  per character), both sent from bit 1 (least significant first), packed into contiguous 20-bit
  blocks, with any unused tail of an alphanumeric message filled with non-printing characters (End
  of Message / End of Text / Null).

The synchronisation and idle codewords are the well-known POCSAG constants `0x7CD215D8` and
`0x7A89C197` (the decoder's host tests round-trip them). M.584-2 gives them as bit tables:
§1.3.1 Table 1 reads out, bit for bit, as `0x7CD215D8` exactly (checked in the PDF text layer and the
page-3 image). **The idle Table 2 (§1.3.4) does not**: both the text layer and the page-4 image read
`0x7A`**`C9`**`C197`, which differs from the universal idle `0x7A89C197` by one bit (ITU bit 10, the
x^22 position). `0x7AC9C197` is not a valid BCH(31,21) codeword (non-zero syndrome `0x1EE`, odd
parity), whereas `0x7A89C197` is - so the printed Table 2 appears to carry a one-bit typo, and the
decoder uses the valid, universally-implemented `0x7A89C197`. That value was also cross-checked
against a public, non-GPL copy of the POCSAG specification ("Specification for a standard Code
Format for use in Wide Area Radiopaging Systems", hosted at The Fringe,
<http://fringe.davesource.com/Fringe/Hacking/Phreaking/Pagers/POCSAG_Format.html>, read 2026-12-05;
it does not itself cite M.584). No decoder source was read; both are prose/table descriptions of the
format, not code. The facts used:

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
  are rendered `*  U  (space)  -  ]  [` (indices 10..15). The primary M.584-2 numeric table (§2.1,
  Table 3) **confirms** 0xA = "Spare", 0xB = "U (urgency indicator)", 0xC = "Space", 0xD = "Hyphen";
  its §2.1 prose also states the format carries "spaces, hyphens, opening and closing brackets, an
  urgency symbol U and one other symbol", so 0xE and 0xF **are** brackets (one opening, one closing).
  The actual glyphs at 0xE/0xF were inspected on the page-5 image of the PDF but render as
  substituted bracket marks I could not resolve to a definite style or direction; the specification
  copy at The Fringe renders them `]` and `[` (used here, with 0xA shown as `*`), while the Wikipedia
  POCSAG article renders them `)` and `(`. Which bracket style/direction is on the air should be
  confirmed against a real capture. `tests/host/test_bitdec.c` only checks that encode and decode
  agree, not that this mapping is the one on the air.
- **Numeric vs. alphanumeric.** M.584-2 assigns the two standard formats to the address function
  bits: numeric uses function 00 (§2.1), alphanumeric 11 (§2.2); functions 01 and 10 carry no
  standard format, and nothing in the message bits themselves marks the format. Because operators
  may deviate and functions 1/2 are unspecified, the decoder produces **both** readings of every
  message and marks `alpha_is_hint` when the function bits are 3; the caller chooses. Neither reading
  is suppressed.
- **Alphanumeric termination.** A 7-bit character of 0x00 (NUL padding) or 0x04 (End Of
  Transmission) ends the alphanumeric reading; other non-printable characters render as `.`.
- **Bad codewords.** A codeword that is not correctable to a valid BCH codeword with even parity
  ends the current page (its content up to that point is kept, with `errors` incremented). The
  standard (§2.5.1) suggests a pager cease decoding on an idle/address codeword or on **two**
  successive indecipherable codewords; ending on the first uncorrectable one is a stricter choice
  for robustness, not the rule from the standard.
- **FSK polarity.** 2-FSK can be received with the two tones swapped, inverting every bit. The
  decoder also searches for the bit-inverse of the synchronisation codeword (`~0x7CD215D8`) and
  inverts that batch's codewords; `inverted` reports when it did.
- **Message length cap.** A page keeps up to `BITDEC_POCSAG_MSG_BYTES * 8` (560) message bits,
  which is `BITDEC_POCSAG_NUM_MAX` (140) numeric digits or `BITDEC_POCSAG_TEXT_MAX` (80) alphabetic
  characters. `truncated` is set only when the message exceeds that buffer, so a long alphanumeric
  page whose numeric reading passes 80 digits is not mislabelled.
- **Incomplete pages.** POCSAG ends a message with an idle or the next address codeword. A page
  that instead ends because the input ran out - a flush at end of stream, the end of a self-
  contained scan chunk, or a broken batch stream - is reported with `incomplete = true`, since its
  message may continue beyond what was captured. This is a reporting choice, not a rule from the
  standard.

## Not yet built

- **TPMS.** The Manchester helper (`bitdec_manchester`, IEEE 802.3 bi-phase-L) is here as the
  shared foundation, but no tyre-pressure vendor profile is included. Differential Manchester is
  deliberately left out for now: it will be added, with its own tests, when a TPMS profile needs
  it, rather than shipped untested. A profile will be added only when `CLEAN-ROOM.md` can name a
  non-GPL source for it (an FCC filing, a vendor datasheet, or an own capture) and a real capture
  confirms it, starting with 315 MHz FSK/Manchester sensors.
- **CRC helpers** for TPMS framing are deferred to that work.
