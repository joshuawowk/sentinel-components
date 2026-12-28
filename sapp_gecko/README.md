# sapp_gecko

Updates Silicon Labs EFR32 USB sticks (Zigbee and Thread adapters) through the Gecko Bootloader's
serial menu: it checks a `.gbl` file, finds the bootloader, sends the file with XMODEM-CRC, reads the
result and starts the application. Plain C: the port, the clock and the file are callbacks
(`include/gecko_io.h`), so it needs no other component.

**State: host tests only.** Nothing has run on a Tab5 or on a real stick. It talks to our own
simulator, which is our reading of the protocol (`CLEAN-ROOM.md` lists what that rests on).

No image is included, and none must be added: the user brings the file.

## Use

```c
gecko_job_cfg_t cfg = {
    .io = {.read = port_read, .write = port_write, .now_ms = port_now, .sleep_ms = port_sleep,
           .set_baud = port_baud, .set_lines = port_lines, .cancelled = user_cancelled},
    .file = {file_read_at, file, size},
    .installed = {0},               /* what is on the stick, if the app knows */
    .xm = {.progress = show_progress},
    .confirm = ask_user,            /* required: nothing is written without it */
    .confirm_reset = ask_reset,     /* before DTR/RTS are pulsed; NULL: never */
    .offer_run = ask_run,           /* after a "no" with the stick in its bootloader */
    .state = show_state,
};
gecko_report_t report;
gecko_job_run(&cfg, &report);       /* blocks: run it on its own task */
show(gecko_result_text(report.code), report.note);
```

| Header | What |
|---|---|
| `gecko_job.h` | The whole update, `gecko_bootloader_find()`, `gecko_bootloader_run()`, result codes and sentences, the facts |
| `gecko_gbl.h` | The `.gbl` parser: in pieces (`init`, `feed`, `finish`) or `gecko_gbl_check_file()` |
| `gecko_menu.h` | The bootloader's menu, version and upload result, from any pieces of text |
| `gecko_xmodem.h` | The XMODEM-CRC sender |

### With `sapp_usbserial`

- Open the port at 115200 8N1 with DTR and RTS released.
- `read`: `usbser_read_some()`, and return -1 when `usbser_state()` is `USBSER_LOST`; otherwise an
  unplugged stick looks like a quiet one.
- `read` must return 0 only after the given time (or at once for 0), and `now_ms` must advance.
- `write`: return 0 when the bytes were sent **and also** when the send timed out with the port still
  there (the missing answer leads to a retry and then to the time-out result). Return non-zero only
  when the port is gone (`usbser_state()` is `USBSER_LOST`): it is reported as a disconnected stick.
- `set_lines`: `usbser_set_ctrl()` (true is asserted). `set_baud`: `usbser_set_baud()`.

## What the app decides

The component refuses bootloader, Secure Engine, encrypted and delta images, files with a tag it does
not know, files without application data and files that write below an application's start
(`0x00004000`, `0x08006000`) or outside those two flash regions. Everything else is a fact in `gecko_facts_t` for `confirm` to show:
`GECKO_FACT_TYPE_CHANGE`, `DOWNGRADE`, `SAME_VERSION`, `CHIP_FAMILY` (the flash address is in
another region than the installed one), `ADDRESS_CHANGE`, the `..._UNKNOWN` ones and `NO_METADATA`. A fact compared with something the app did not say is reported as unknown, never as
fine.

A `.gbl` does not say which board it is for. The app should show the file's name and have the user
confirm the adapter.

`report.stick_changed` says that a block was sent, so the old image may be partly or wholly
overwritten.

## Entering the bootloader

The job asks for the menu at 115200 and accepts only one with the "Gecko Bootloader v" banner. If
there is none, `set_lines` is given and `confirm_reset` agrees, it pulses (DTR off, RTS on) 0.1 s,
(on, off) 0.5 s, then both off, twice at most. On many boards, ESP32 ones too, that is a reset, so the
app asks first. When the user then declines the write, `offer_run` can start the application again.
A stick that enters only by a button or by a command of its application must already be in the
bootloader. Software entry (EZSP, Spinel, CPC) is not part of this component yet.

## Tests

`tests/host/gecko/`: the parser (every cut, bad CRC, refused kinds, impossible lengths, damaged
metadata, random damage), the menu (every split position), XMODEM (NAK, CAN, lost and doubled ACK,
timeouts, wrap after block 255, cancel) and the whole job over a pseudo-terminal against
`sim_gecko.py`, all with ASan and UBSan:

```sh
cmake -S tests/host -B build/host && cmake --build build/host && ctest --test-dir build/host -R gecko
```

`sim_gecko.py` also runs on its own and prints the path of its pseudo-terminal.
