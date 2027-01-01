#!/bin/bash
# The NVS power cut test, in an ESP-IDF environment (or the espressif/idf image): tests/nvs_page/run.sh [BUILD_DIR]
# Once with the fix of idf_fixes/nvs_page, where nothing may be lost, and once without, where the test must find the loss.
set -eu
cd "$(dirname "$0")"
out=$(realpath -m "${1:-build}")
mkdir -p "$out"
build() {   # NAME ON|OFF
    idf.py --preview -B "$out/$1" -D SDKCONFIG="$out/$1/sdkconfig" -D IDF_TARGET=linux -D NVS_FIX="$2" build > "$out/$1.log" 2>&1 ||
        { grep -n -A12 -E "error|FAILED|undefined" "$out/$1.log" | head -60 || tail -40 "$out/$1.log"; exit 1; }
}
build fixed ON
build plain OFF
grep "NVS:" "$out/fixed.log"
echo "== with the fix"
time timeout 300 "$out/fixed/test_nvs_page.elf"
echo "== without it (the test must find the loss)"
rc=0
timeout 300 "$out/plain/test_nvs_page.elf" > "$out/plain.txt" || rc=$?
grep -m 3 "the first after" "$out/plain.txt" || true
tail -1 "$out/plain.txt"
[ "$rc" = 1 ] || { echo "expected a loss without the fix (status 1), got status $rc: does this ESP-IDF have the fix?"; exit 1; }
