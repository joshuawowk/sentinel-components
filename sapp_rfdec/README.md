# sapp_rfdec

Decoders for 433.92 MHz and 315 MHz on-off-keyed remotes and sensors (North America). Input is one
burst of pulse and gap durations in microseconds, as the CC1101 module captures them
(`srp_cc_pulses_t`: carrier on first, then off, alternating). Plain C99, no ESP-IDF, no heap.
`tests/host/test_rfdec.c` runs it on a PC. Header: `include/rfdec.h`.

| Protocol | What comes out |
|---|---|
| EV1527 | 20-bit id, 4 data bits |
| PT2262 | 12 tri-state symbols (0, 1, F); id is the first 8, button the last 4 when none is F |
| HT12E | 8 address bits, 4 data bits |
| Oregon Scientific v2.1 and v3 | THGR122N / THGN123N (1D20), THGR810 (F824, F8B4): temperature, humidity, channel, battery. THN132N (EC40): temperature. Other IDs: model and raw nibbles |
| anything else | `rfdec_analyze()`: PWM, PPM or Manchester guess, the two timings and a bit string; with `opts.generic` the bits come back as an `RFDEC_GENERIC` message |

```c
rfdec_msg_t m[4];
size_t n = rfdec_decode(us, count, NULL, m, 4);
for (size_t i = 0; i < n; i++) {
    char line[96];
    rfdec_format(&m[i], line, sizeof line);   /* "EV1527 id 0x5A3C1 button 0x4 x3" */
}
```

## Things to know

- **Repeats.** Fixed-code remotes need 2 identical frames in a burst by default (`min_repeats`),
  which keeps noise out; Oregon needs 1 because its checksum does that job.
- **Capture end gap.** The sync gap of EV1527 and PT2262 is 31 base clocks, over 10 ms once the
  clock is above about 320 us. With the default 10 ms end gap every burst then holds one frame and
  `min_repeats` 2 is never met. For remotes ask the C5 for a longer end gap
  (`srp_cc_pulses_req_t.end_gap_us`, 40000 is enough), or set `min_repeats` to 1.
- **EV1527 and PT2262 look the same** on the air. A frame that is a valid tri-state code is reported
  as PT2262, the rest as EV1527.
- **Where the details came from** and what was guessed: `CLEAN-ROOM.md`. It also says which
  sources were not used.
