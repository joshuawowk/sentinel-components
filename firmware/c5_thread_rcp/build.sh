#!/usr/bin/env bash
# Build both Thread RCP images, check them, and put them in OUT (default: out/) with their checksums.
# Run it in an ESP-IDF v6.1.1 shell (. "$IDF_PATH/export.sh"). CI (.github/workflows/ci.yml, job
# c5-thread-rcp) and the release workflow (release.yml, job thread-build) both run this script, so
# the images CI checks are built the way a release's are.
#   build.sh [OUT]
set -euo pipefail
cd "$(dirname "$0")"
out=${1:-out}
part=$((0x100000))      # the factory app partition in partitions.csv

echo "== uart"
idf.py -B build -D SDKCONFIG=build/sdkconfig \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults" build
idf.py -B build merge-bin -o c5-thread-rcp-uart.bin
echo "== usb"
idf.py -B build-usb -D SDKCONFIG=build-usb/sdkconfig \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.usb" build
idf.py -B build-usb merge-bin -o c5-thread-rcp-usb.bin

# A Kconfig choice that cannot be met falls back to its default and the build still passes, so
# check that each variant ended up with the options that define it.
need() { grep -qxF -- "$2" "$1/sdkconfig" || { echo "$1: sdkconfig lacks: $2"; exit 1; }; }
for d in build build-usb; do
    need $d 'CONFIG_IDF_TARGET="esp32c5"'
    need $d 'CONFIG_OPENTHREAD_ENABLED=y'
    need $d 'CONFIG_OPENTHREAD_RADIO=y'
    need $d '# CONFIG_OPENTHREAD_RCP_SPI is not set'
    need $d '# CONFIG_OPENTHREAD_RCP_SPINEL_CONSOLE is not set'
    need $d 'CONFIG_LOG_DEFAULT_LEVEL_NONE=y'
    need $d 'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"'
done
need build 'CONFIG_OPENTHREAD_RCP_UART=y'
need build 'CONFIG_OPENTHREAD_UART_PIN_MANUAL=y'
need build 'CONFIG_OPENTHREAD_UART_TX_PIN=11'
need build 'CONFIG_OPENTHREAD_UART_RX_PIN=12'
need build 'CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y'
need build-usb 'CONFIG_OPENTHREAD_RCP_USB_SERIAL_JTAG=y'
need build-usb '# CONFIG_OPENTHREAD_RCP_UART is not set'
need build-usb 'CONFIG_ESP_CONSOLE_UART_DEFAULT=y'
need build-usb 'CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y'
need build-usb 'CONFIG_BOOTLOADER_LOG_LEVEL_NONE=y'

# The app against its partition.
for d in build build-usb; do
    n=$(stat -c %s "$d/esp_ot_rcp.bin")
    line=$(printf '%-10s app %8d bytes of %d, free %7d (%d.%d%% used)' "$d" "$n" "$part" "$((part-n))" "$((n*100/part))" "$((n*1000/part%10))")
    echo "$line"
    [ -z "${GITHUB_STEP_SUMMARY:-}" ] || echo "$line" >> "$GITHUB_STEP_SUMMARY"
    [ "$n" -lt "$part" ] || { echo "$d: the app does not fit its partition"; exit 1; }
done

# Layout the launcher's c5fw accepts (see tools/c5img_check.py).
python3 ../../tools/c5img_check.py build/c5-thread-rcp-uart.bin build-usb/c5-thread-rcp-usb.bin

mkdir -p "$out"
cp build/c5-thread-rcp-uart.bin build-usb/c5-thread-rcp-usb.bin "$out/"
(cd "$out" && sha256sum c5-thread-rcp-uart.bin c5-thread-rcp-usb.bin > c5-thread-rcp-SHA256SUMS.txt && cat c5-thread-rcp-SHA256SUMS.txt)
