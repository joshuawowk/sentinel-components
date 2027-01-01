# NVS keeps a blob through a power cut

Every project that builds `sapp_core` or `tab5_board` gets this fix, without a line in its own files. That is every app on
sentinel-components, and the launcher.

## The bug

`nvs_set_blob()` writes the new value beside the old one and erases the old one last, so after a power cut one of the two should be there.
In one moment neither is: when the last item on a flash page is a piece of the new blob, the page also holds a piece of the old one,
and the power goes before the next write. At the next start `Page::mLoadEntryTable()` looks for a duplicate of the page's last item by
its key, not by the number of the piece, and erases the old piece. Then the clean-up at the start finds two incomplete blobs and erases
both, and `nvs_get_blob()` says `ESP_ERR_NVS_NOT_FOUND`.

It is 1 to 2 words out of all that a save writes, so it is rare, but what is lost is the whole value: an app's record, its keys, its data. Small
values (`nvs_set_i32()`, `nvs_set_str()`) are not affected.

Espressif knows it ([issue 19212](https://github.com/espressif/esp-idf/issues/19212)) and fixed it on `master` on 2026-12-22 (commit `e4cd1639f8ee`). On
2026-12-31 no release had the fix. ESP-IDF 5.4.1, 5.4.4, 5.5.6 and 6.1.1 lose a blob in `tests/nvs_page`.

## The fix

The same condition as Espressif's: a piece of a blob is no duplicate. `Storage::init()`, which knows the pieces' numbers, sorts them out.

```cpp
if (lastItemIndex != INVALID_ENTRY && item.datatype != nvs::ItemType::BLOB_DATA) {
```

It works when NVS starts, not when it writes. So an app with the fix also keeps what an older version left behind in that moment, if the older
version hasn't started again since.

## How it is built

- `sapp_core` and `tab5_board` include `fix.cmake` from their `project_include.cmake`, which ESP-IDF reads in every project that builds them.
- At the end of the project's `CMakeLists.txt`, `patch_nvs.py` copies `nvs_page.cpp` of the ESP-IDF in use to `idf_fixes/sn_nvs_page.cpp` in the build
  folder with the one line changed, and `nvs_flash` is built from the copy. The installed ESP-IDF is not changed.
- If the line isn't there exactly once, the build stops and says so. If the source has the fix already, nothing is replaced.
- After linking, each build looks at its own ELF file and stops if NVS's page code is in it without the fix. The copy carries the symbol `sn_nvs_page_fixed`,
  which takes no space in the image, and its own file name shows in the map file: `libnvs_flash.a(sn_nvs_page.cpp.obj)`.
- A project without NVS builds as before.

The build says which it is:

    -- NVS: built from a copy of ESP-IDF's nvs_page.cpp that keeps a blob through a power cut
    -- NVS: the fixed page code is linked

## Who is covered

| | From |
|---|---|
| An app with `sapp_core` or `tab5_board` | its first release with a sentinel-components release that has this folder (the first after v0.40.0) |
| The launcher, which builds `tab5_board` | the same |
| A project with other parts of sentinel-components only | not by itself: `include(<sentinel-components>/idf_fixes/nvs_page/fix.cmake)` after `project()` in its `CMakeLists.txt` |
| The ESP32-C5 images in `firmware/` | not covered: they build neither component |
| An app on PlatformIO with the Arduino framework | not covered: it links a ready-made `libnvs_flash.a`, so there is no source to replace |

An app that never uses `nvs_set_blob()` itself can still hold blobs: `sapp_core`'s crash record, Wi-Fi and Bluetooth store some.

## A new ESP-IDF

When the build stops with "not one the fix knows", look at `Page::mLoadEntryTable()` in the new `components/nvs_flash/src/nvs_page.cpp`, under "check that last
item is not duplicate":

- The condition names `BLOB_DATA`, in other words: the fix is in. Widen `FIXED` in `patch_nvs.py`.
- It doesn't: adapt `OLD` and `NEW`, and run `tests/nvs_page/run.sh` with that ESP-IDF. It cuts a save at every word, with the fix and without.

**When this can go:** once every ESP-IDF that the apps and the launcher are built with has the fix. The build then says "idf_fixes/nvs_page does nothing", and the
test stops because it finds no loss without the fix. Then delete this folder, the two `project_include.cmake`, `tests/nvs_page`, its CI job and the check in
`test_apps/build_all/check_camera_wraps.cmake`.
