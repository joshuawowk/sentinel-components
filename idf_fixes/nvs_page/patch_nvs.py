#!/usr/bin/env python3
# Copyright (c) 2026 Joshua Wowk. Part of sentinel-components (see README.md beside this file).
"""Write a copy of ESP-IDF's nvs_page.cpp with the one condition that keeps a blob through a power cut.

    patch_nvs.py SOURCE COPY

Exit status: 0 the copy is written (only when its content changed, so incremental builds stay incremental);
3 SOURCE has the fix already, no copy; 1 SOURCE doesn't hold the line exactly once (the reason is on stderr).
"""
import os
import re
import sys

# ESP-IDF's own lines (Apache-2.0), the same in 5.4.1 to 6.1.1.
OLD = """\
        // check that last item is not duplicate
        if (lastItemIndex != INVALID_ENTRY) {
"""
# The condition of ESP-IDF's commit e4cd1639f8ee (2026-12-22, master).
NEW = """\
        // check that last item is not duplicate
        // Sentinel fix: a piece of a blob is no duplicate of the same key's older blob. Storage::init() sorts them out.
        if (lastItemIndex != INVALID_ENTRY && item.datatype != nvs::ItemType::BLOB_DATA) {
"""
FIXED = re.compile(r"if\s*\(\s*lastItemIndex\s*!=\s*INVALID_ENTRY\s*&&\s*item\.datatype\s*!=\s*(nvs::)?ItemType::BLOB_DATA\s*\)")
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)      # what a comment says is not in the code
# A symbol without a byte in the image: it is in the ELF file exactly when this copy is linked (check_nvs.cmake).
MARKER = """
// Sentinel fix: for the check after linking
__asm__(".global sn_nvs_page_fixed\\n.set sn_nvs_page_fixed, 1");
"""


def fixed(text):
    return FIXED.search(COMMENT.sub(" ", text)) is not None


def main():
    source, copy = sys.argv[1:3]
    with open(source, encoding="utf-8", newline="") as f:
        text = f.read().replace("\r\n", "\n")
    if fixed(text):
        return 3
    n = text.count(OLD)
    if n != 1 or not fixed(text.replace(OLD, NEW)):
        print(f"{source} holds the line that loses a blob {n} times instead of once:\n{OLD}", file=sys.stderr)
        return 1
    text = ("// ESP-IDF's nvs_page.cpp, copied and changed at build time by sentinel-components (idf_fixes/nvs_page): see \"Sentinel fix\".\n"
            + text.replace(OLD, NEW) + MARKER)
    try:
        with open(copy, encoding="utf-8") as f:
            if f.read() == text:
                return 0
    except FileNotFoundError:
        os.makedirs(os.path.dirname(os.path.abspath(copy)), exist_ok=True)
    with open(copy, "w", encoding="utf-8") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
