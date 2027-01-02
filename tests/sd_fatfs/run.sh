#!/bin/bash
# tab5_board/sd_fat32.c judged by others: ESP-IDF's own FatFs, built for the PC, and fsck.fat. In an ESP-IDF environment (or the
# espressif/idf image) with dosfstools and util-linux: tests/sd_fatfs/run.sh [WORK_DIR]. The cards are sparse files, a few hundred MB on disk in all.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
fat="$IDF_PATH/components/fatfs/src"
board="$here/../../tab5_board"
out=$(realpath -m "${1:-build/sd_fatfs}")
PATH=$PATH:/usr/sbin:/sbin
command -v fsck.fat blkid > /dev/null || { echo "fsck.fat (dosfstools) or blkid is missing"; exit 2; }
mkdir -p "$out"
export ASAN_OPTIONS=detect_leaks=0     # FatFs of ESP-IDF 5.4 keeps its buffer when a mount fails
# ESP-IDF's FatFs is not ours to warn about.
gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment -I"$here/stub" -I"$fat" -c "$fat/ff.c" -o "$out/ff.o"
gcc -O1 -g -w -I"$here/stub" -I"$fat" -c "$fat/ffunicode.c" -o "$out/ffunicode.o"
gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$here/stub" -I"$fat" -I"$board" -I"$board/include" \
    "$here/main.c" "$board/sd_fat32.c" "$out/ff.o" "$out/ffunicode.o" -o "$out/sd_fatfs"
cd "$out"
for sectors in 100000 1000000 3900000 15523840 62333952 124735488 249737216 1000215216 1953525168; do     # 51 MB to 1 TB
    ./sd_fatfs make "$sectors"
    fsck.fat -n card.part > fsck.txt || { cat fsck.txt; exit 1; }
    # Its complaints that don't change its status: a label that differs, a dirty bit, free space that is counted wrong.
    if [ "$(wc -l < fsck.txt)" != 2 ]; then cat fsck.txt; exit 1; fi
    tail -1 fsck.txt
done
# A card that had a GPT, with its copy at the end: no longer there for a computer.
./sd_fatfs gpt 2000000
if [ "$(blkid -p -s PTTYPE -o value card.img)" != gpt ]; then echo "the test's own GPT is not seen"; exit 1; fi
./sd_fatfs over card.img
[ "$(blkid -p -s PTTYPE -o value card.img)" = dos ] || { blkid -p card.img; exit 1; }
for sectors in 3900000 15523840 62333952; do
    ./sd_fatfs cuts "$sectors"
done
rm -f card.head card.part card.img
