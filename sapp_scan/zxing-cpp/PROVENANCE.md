# zxing-cpp (vendored)

- Upstream: https://github.com/zxing-cpp/zxing-cpp, commit in `UPSTREAM` (v3.2.1 line).
- License: Apache-2.0, `LICENSE` here.
- Taken: `core/CMakeLists.txt`, `core/*.in` and `core/src/`, unchanged except as listed below, without `core/src/libzint`
  (barcode writing) and `core/src/libzueci` (ECI character-set tables). The component builds the
  readers only (`ZXING_WRITERS=OFF`, `ZXING_ENABLE_UNICODE=OFF`, MaxiCode off).
- To update: copy the same parts from a newer upstream commit and change `UPSTREAM`.
- Changes:
  - `core/CMakeLists.txt`: the installation section is skipped under ESP-IDF
    (`if (NOT ESP_PLATFORM)`; `configure_file(Version.h.in Version.h)` moved above it), because
    `install(EXPORT)` fails on a target that links ESP-IDF's component libraries.
  - `core/src/BitArray.h`: the `appendBits(uint32_t, int)` overload is a template for any
    unsigned type, because on the RISC-V ESP toolchain `uint32_t` is `unsigned long` and calls
    with an `unsigned int` (`0xffffffff`) were ambiguous between it and `appendBits(int, int)`.
  - `core/src/ReaderOptions.h`, `ReadBarcode.cpp`, `qrcode/QRReader.cpp`, `QRDetector.h`, `QRDetector.cpp`: `setGiveUp()`, a function that is asked between two steps of
    reading QR codes and can end the reading (`scan_opts_t.give_up`).
- `../CMakeLists.txt` builds the library as C++20 (`-std=gnu++20` after ESP-IDF's own `-std`) and
  without position-independent code (upstream turns it on; with it, thread-local variables
  need `__tls_get_addr`, which the ESP-IDF 5.4 link does not have).
