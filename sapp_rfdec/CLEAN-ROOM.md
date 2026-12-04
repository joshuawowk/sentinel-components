# Clean-room record for sapp_rfdec

`rfdec.c` was written from chip datasheets and one public protocol document, and from the task
brief. This file lists every source read, what was taken from it, and what is a guess.

**No forbidden source was consulted.** No code, repository, code page, issue or wiki of rtl_433,
rc-switch / RCSwitch, Flipper Zero firmware, RadioHead, any Arduino library, or any other GPL or
LGPL decoder was opened, read or searched for, and none was used to check a detail. Web searches
were for the datasheets and the protocol document by name only.

The web tool used to read the documents returned a text summary of each page, not the page
itself, and the waveform figures in the datasheets did not survive it. Details that live only in
a figure are marked "from the brief" or "guess" below.

## Sources read

### Oregon Scientific RF Protocol Description (versions 1.0, 2.1, 3.0), June 2011
- URL: https://espruino.com/forumattachments/e25dc526588cdb17475ca319d441e837a76f32df.pdf
  (a mirror of the public document, usually named OregonScientific-RF-Protocols.pdf)
- Taken from it:
  - OOK Manchester coding, a 0 is an off-to-on transition at mid-bit, a 1 is on-to-off; 1024 Hz
    bit rate (about 977 us per bit); pulses on the air are shorter than ideal.
  - v2.1 doubles every bit (the inverted bit first, then the original); the receiver keeps
    every second bit; pairs 00 and 11 are errors. v2.1 preamble is 16 ones (32 bits as sent),
    v3 is 24 ones; the sync is the nibble 0101 sent least significant bit first (an A).
  - Nibbles are sent least significant bit first; multi-digit values are BCD, least significant
    digit first.
  - Checksum for v2.1 and v3: the 8-bit sum of the nibbles from the sensor ID up to the nibble
    before the checksum, sent low nibble first; the document's worked example (THGR122NX,
    `1D20485C480882835`, checksum 0x53) is a test vector in tests/host/test_rfdec.c.
  - Payload layout: nibbles 0-3 sensor ID, 4 channel (1, 2, 4 for channels 1 to 3), 5-6 rolling
    code, 7 flags (0x4 is battery low), 8-10 temperature in BCD with a sign in nibble 11 (non-zero
    is negative), 12-13 humidity, then the checksum and a two-nibble post-amble.
  - Message lengths without post-amble: 17 nibbles for 1D20 (THGN123N, THGR122NX), F824
    (THGR810, THGN801) and F8B4 (THGR8101); 14 nibbles for EC40 (THN132N, THR238NF).

### EV1527
- "EV1527" datasheet (a Chinese-language copy, part C108704 at LCSC):
  https://atta.szlcsc.com/upload/public/pdf/source/20170918/C108704_1505726808528976126.pdf
- Taken from it: 20 address bits (C0 to C19) then 4 data bits (D0 to D3); the base unit is 8
  oscillator clocks ("1 LCK"); a bit is 16 of those units in two parts of 4 and 12 (the table
  header says 16 LCK); the code word is sync, address, data.
- From the brief, not legible in the datasheet text: a 0 is 1T high and 3T low, a 1 is 3T high
  and 1T low, the sync is 1T high and 31T low.

### PT2262
- The 2262 encoder datasheet (the HX2262 copy of the Princeton PT2262 sheet, on mikrocontroller.net):
  https://www.mikrocontroller.net/attachment/599366/HX2262.pdf
- Taken from it: the unit alpha is one oscillator clock; an address/data bit is 32 alpha in two
  pulse cycles; address pins are 0, 1 or open ("F"), data pins only 0 or 1; up to 12 address
  bits, fewer when data pins are used (A7/D4 to A11/D0 are shared); code word order A0 to A11 then
  sync; the sync is "4 bits long with 1/8 bit width pulse", that is a 4 alpha pulse in 128 alpha;
  a code word is 12 bits plus sync (512 alpha); a frame is four code words.
- Also read (a different page of the same chip family, no waveform detail):
  https://www.digikey.in/htmldatasheets/production/2102922/0/0/1/pt2262.html
  (12 tri-state address pins, up to 6 data pins, 3^12 codes.)
- From the brief, not legible in the datasheet text: the high and low shapes of 0, 1 and F: 0 is
  two (4 alpha, 12 alpha) pairs, 1 is two (12, 4) pairs, F is one of each, in that order.

### HT12E
- HT12 series datasheet (HT12D/HT12E/HT12F) from Holtek:
  https://www.komponenten.es.aau.dk/fileadmin/komponenten/Data_Sheet/Linear/HT12D.pdf
- HT12E datasheet text: https://piekarz.pl/pdf/17226
- Taken from them: a word is 12 bits, A0 to A7 then AD8 to AD11 (8 address and 4 data bits for the
  HT12E); the "Pilot & Sync" comes first; a word is repeated four times while TE is low; the
  decoder checks the address three times.
- From the brief, not legible in the datasheet text: each bit is 3 oscillator periods; the pilot
  is 12 bits (36 periods) low.

## Guesses and choices

- **HT12E bit shape.** The datasheet figure for the bit waveform was not readable. A 0 is taken as
  1 period high and 2 low, a 1 as 2 high and 1 low (the brief's "high-low-low" for 0). The 1/3-bit
  sync pulse after the pilot is not decoded as a separate pulse: the decoder uses the long gap
  (pilot plus the last bit's low time) as the word boundary and does not need the sync pulse.
  If real HT12E captures differ, this is the place to look.
- **HT12E words** must be 12 pairs between two long gaps, or between a burst edge and a long gap,
  or a long gap and the burst end. A single word at the start of a burst with no long gap is not
  decoded, to keep EV1527 frames from being mistaken for HT12E words.
- **EV1527 against PT2262.** The two have the same waveform: sync and 24 pulse pairs. The decoder
  reports PT2262 when the frame is a valid tri-state code (a symbol is two pairs, and a long pair
  followed by a short pair is not a symbol), and EV1527 otherwise. About 3 in 100 random
  EV1527 codes are also valid tri-state codes and are reported as PT2262.
- **PT2262 split.** Address and data pins share the last positions, so the split depends on the
  encoder's wiring. The decoder reports the first 8 symbols as the id and the last 4 as the
  button when none of them is F; the full 12-symbol code is always in bits.
- **Bit order.** The first bit sent is the most significant bit of id and button for EV1527 and
  HT12E (the datasheets list C0 first, D0 last, and that order is kept as "first sent first").
- **Oregon channel.** Channels 1 to 3 are 1, 2, 4 in the document; 8 is read as channel 4.
- **Oregon THGR810 (F824, F8B4).** The document gives these the same layout as 1D20; the channel
  coding of the THGR810 family beyond channel 3 is not in it.
- **Oregon unknown IDs** (1A2D, 1A3D, 2D10 and so on, whose layouts the text does not give):
  reported as model and raw nibbles when some length from 12 to 24 nibbles has a matching
  checksum. The 8-bit sum is weak, so such a match can be a false positive about once in 256
  tries per length.
- **Oregon half-bit time** is measured from the burst (three starting guesses, each refined by
  rounding every duration to one or two half bits), because the real rate varies from sensor to
  sensor. Pulse shortening up to about 140 us (the document gives about 93 us for v2.1 and 138 us
  for v3) is tolerated by the rounding.
- **Preamble lengths required:** 10 ones for v3, 8 undoubled ones for v2.1, since the first bits are
  often lost by the receiver.
- **Glitch threshold:** durations under 50 us are merged into the neighboring durations. The
  capture already drops those under about 30 us.
