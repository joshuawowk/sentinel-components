/* Image kinds, offsets, sidecar names, region checks, chip names and the chip-mismatch rule, backup names. */
#include <string.h>
#include "imgrules.h"
#include "t.h"

int main(void)
{
    /* ---- what counts as an image ---- */
    CHECK(img_classify("myapp", true, true) == IMG_BUILD);
    CHECK(img_classify("backup", true, false) == IMG_NONE);         /* a folder without flasher_args.json */
    CHECK(img_classify(".hidden", true, true) == IMG_NONE);
    CHECK(img_classify("fw-merged.bin", false, false) == IMG_MERGED);
    CHECK(img_classify("fw-factory.bin", false, false) == IMG_MERGED);
    CHECK(img_classify("FW-MERGED.BIN", false, false) == IMG_MERGED);
    CHECK(img_classify("merged.bin", false, false) == IMG_BIN);     /* needs the "-" */
    CHECK(img_classify("app.bin", false, false) == IMG_BIN);
    CHECK(img_classify("App.BIN", false, false) == IMG_BIN);
    CHECK(img_classify("app.bin.offset", false, false) == IMG_NONE);
    CHECK(img_classify("notes.txt", false, false) == IMG_NONE);
    CHECK(img_classify(".bin", false, false) == IMG_NONE);
    CHECK(img_classify("", false, false) == IMG_NONE);
    CHECK(img_classify(NULL, false, false) == IMG_NONE);
    CHECK(img_classify("._app.bin", false, false) == IMG_NONE);     /* macOS resource forks */

    char a[40], b[40];
    img_sidecar_names("app.bin", a, b, sizeof(a));
    CHECK(!strcmp(a, "app.bin.offset") && !strcmp(b, "app.offset"));
    img_sidecar_names("boot.BIN", a, b, sizeof(a));
    CHECK(!strcmp(a, "boot.BIN.offset") && !strcmp(b, "boot.offset"));
    CHECK(IMG_OFFSET_CHOICES[0] == 0 && IMG_OFFSET_CHOICES[1] == 0x1000 && IMG_OFFSET_CHOICES[2] == 0x8000 &&
          IMG_OFFSET_CHOICES[3] == 0x10000);

    /* ---- offsets ---- */
    uint32_t v = 77;
    CHECK(off_parse("0x1000", &v) && v == 0x1000);
    CHECK(off_parse("0X10000", &v) && v == 0x10000);
    CHECK(off_parse("4096", &v) && v == 4096);
    CHECK(off_parse("  0x8000\r\n", &v) && v == 0x8000);
    CHECK(off_parse("0", &v) && v == 0);
    CHECK(off_parse("0xdeadbe", &v) && v == 0xdeadbe);
    v = 77;
    CHECK(!off_parse("", &v) && v == 77);
    CHECK(!off_parse("0x", &v));
    CHECK(!off_parse("abc", &v));
    CHECK(!off_parse("0x10 0x20", &v));
    CHECK(!off_parse("-4096", &v));
    CHECK(!off_parse("0x1000junk", &v));
    CHECK(!off_parse("0x80000000", &v));                            /* 2 GiB and up is no flash offset */
    CHECK(!off_parse("99999999999999999999", &v));                  /* no overflow wrap */
    CHECK(!off_parse(NULL, &v));
    CHECK(off_valid(0) && off_valid(0x1000) && off_valid(0x10000) && !off_valid(0x1004) && !off_valid(1));
    CHECK(pad4(0) == 0 && pad4(1) == 4 && pad4(4) == 4 && pad4(5) == 8 && pad4(0x10001) == 0x10004);
    CHECK(flashsize_parse("2MB") == 2u << 20 && flashsize_parse("16MB") == 16u << 20 && flashsize_parse("256KB") == 256u << 10);
    CHECK(flashsize_parse("3MB") == 0 && flashsize_parse("") == 0 && flashsize_parse(NULL) == 0 && flashsize_parse("detect") == 0);

    /* ---- regions ---- */
    int bad;
    region_t r1[] = {{0x1000, 0x6000}, {0x8000, 0x1000}, {0x10000, 0x100000}};
    CHECK(regions_check(r1, 3, 0, &bad) == REG_OK && bad == -1);
    CHECK(regions_check(r1, 3, 4u << 20, &bad) == REG_OK);
    CHECK(regions_check(r1, 3, 0x110000, &bad) == REG_OK);                 /* ends exactly at the end */
    CHECK(regions_check(r1, 3, 0x10FFFF, &bad) == REG_BEYOND_FLASH && bad == 2);
    CHECK(regions_check(r1, 0, 0, &bad) == REG_EMPTY);
    region_t r2[] = {{0x1000, 0x7001}, {0x8000, 0x1000}};                  /* 0x7001 pads to 0x7004: ends at 0x8004 */
    CHECK(regions_check(r2, 2, 0, &bad) == REG_OVERLAP && bad == 1);
    region_t r3[] = {{0x10000, 0x1000}, {0x1000, 0x1000}};                 /* any order */
    CHECK(regions_check(r3, 2, 0, &bad) == REG_OK);
    region_t r4[] = {{0x0, 0x4000}, {0x1000, 0x10}};                       /* one inside the other */
    CHECK(regions_check(r4, 2, 0, &bad) == REG_OVERLAP);
    region_t r5[] = {{0x1001, 0x10}};
    CHECK(regions_check(r5, 1, 0, &bad) == REG_UNALIGNED && bad == 0);
    region_t r6[] = {{0x1000, 0}};
    CHECK(regions_check(r6, 1, 0, &bad) == REG_EMPTY && bad == 0);
    region_t r7[] = {{0xFFFFF000u, 0x2000}};
    CHECK(regions_check(r7, 1, 0, &bad) == REG_TOO_LONG);
    region_t r8[] = {{0x1000, 0xFFFFFFFFu}};
    CHECK(regions_check(r8, 1, 0, &bad) == REG_TOO_LONG);
    region_t r9[] = {{0x0, 0x1000}, {0x1000, 0x1000}};                     /* touching is not overlapping */
    CHECK(regions_check(r9, 2, 0x2000, &bad) == REG_OK);
    CHECK(strlen(regcheck_text(REG_OVERLAP)) > 5);

    /* ---- chips ---- */
    CHECK(chip_from_name("esp32") == 1 && chip_from_name("ESP32") == 1);
    CHECK(chip_from_name("esp32s3") == 4 && chip_from_name("ESP32-S3") == 4 && chip_from_name("esp32_s3") == 4);
    CHECK(chip_from_name("esp32c6") == 8 && chip_from_name("esp32p4") == 9 && chip_from_name("esp32h2") == 7);
    CHECK(chip_from_name("esp32c61") == 10);
    CHECK(chip_from_name("esp8266") == 0);
    CHECK(chip_from_name("esp33") == CHIP_UNKNOWN && chip_from_name("") == CHIP_UNKNOWN && chip_from_name(NULL) == CHIP_UNKNOWN);
    CHECK(chip_from_name("esp32s3-and-a-very-very-long-name-that-overflows") == CHIP_UNKNOWN);
    for (int i = 0; i < CHIP_COUNT; i++) {          /* every key finds itself, every display name too */
        CHECK(chip_from_name(chip_key(i)) == i);
        CHECK(chip_from_name(chip_name(i)) == i);
    }
    CHECK(!strcmp(chip_name(4), "ESP32-S3") && !strcmp(chip_key(2), "esp32s2") && !strcmp(chip_name(-1), "unknown chip"));
    CHECK(chip_bootloader_offset(1) == 0x1000 && chip_bootloader_offset(2) == 0x1000 && chip_bootloader_offset(4) == 0 &&
          chip_bootloader_offset(3) == 0 && chip_bootloader_offset(8) == 0 && chip_bootloader_offset(7) == 0 &&
          chip_bootloader_offset(9) == 0x2000);
    CHECK(!chip_flashable(0) && chip_flashable(1) && chip_flashable(4) && !chip_flashable(14) && !chip_flashable(-1));

    /* ---- the mismatch rule ---- */
    CHECK(chip_check("esp32", 1) == CHIPCHK_OK);
    CHECK(chip_check("esp32s3", 4) == CHIPCHK_OK);
    CHECK(chip_check("esp32s3", 1) == CHIPCHK_MISMATCH);            /* an S3 image on an ESP32 */
    CHECK(chip_check("esp32", 4) == CHIPCHK_MISMATCH);
    CHECK(chip_check("esp32c3", 8) == CHIPCHK_MISMATCH);
    CHECK(chip_check("esp32s2", 4) == CHIPCHK_MISMATCH);
    CHECK(chip_check("", 1) == CHIPCHK_NO_INFO && chip_check(NULL, 4) == CHIPCHK_NO_INFO);
    CHECK(chip_check("esp99", 1) == CHIPCHK_UNKNOWN_NAME);
    CHECK(chip_check("esp32", 0) == CHIPCHK_NOT_FLASHABLE);         /* an ESP8266 is out */
    CHECK(chip_check("", CHIP_UNKNOWN) == CHIPCHK_NOT_FLASHABLE);
    CHECK(chipchk_refuses(CHIPCHK_MISMATCH) && chipchk_refuses(CHIPCHK_UNKNOWN_NAME) && chipchk_refuses(CHIPCHK_NOT_FLASHABLE));
    CHECK(!chipchk_refuses(CHIPCHK_OK) && !chipchk_refuses(CHIPCHK_NO_INFO));
    char why[200];
    chip_explain(why, sizeof(why), "esp32s3", 1, CHIPCHK_MISMATCH);
    CHECK(strstr(why, "ESP32-S3") && strstr(why, "ESP32") && strstr(why, "not written"));
    chip_explain(why, sizeof(why), "esp99", 1, CHIPCHK_UNKNOWN_NAME);
    CHECK(strstr(why, "esp99"));
    chip_explain(why, sizeof(why), "", 4, CHIPCHK_NO_INFO);
    CHECK(strstr(why, "does not say"));

    /* ---- backup names ---- */
    const uint8_t mac[6] = {0xAA, 0xBB, 0x0C, 0x01, 0x02, 0xFF};
    char nm[64];
    backup_name(nm, sizeof(nm), mac, 2026, 12, 3, 10, 15, 30);
    CHECK(!strcmp(nm, "aabb0c0102ff-20261203-101530.bin"));
    backup_name(nm, sizeof(nm), mac, 1970, 1, 1, 0, 0, 5);
    CHECK(!strcmp(nm, "aabb0c0102ff-nodate.bin"));
    backup_name(nm, sizeof(nm), mac, 2026, 1, 2, 3, 4, 5);
    CHECK(!strcmp(nm, "aabb0c0102ff-20260102-030405.bin"));
    CHECK(!strchr(nm, ':'));                                        /* FAT cannot hold colons */
    /* ---- what the target says about itself ---- */
    uint32_t use = 0;
    CHECK(write_check(true, false, false, false, 4u << 20, 0, &use) == WCHK_OK && use == (4u << 20));
    CHECK(write_check(true, true, false, false, 4u << 20, 0, &use) == WCHK_FLASH_ENC);
    CHECK(write_check(true, false, true, false, 4u << 20, 0, &use) == WCHK_SECURE_BOOT);
    CHECK(write_check(true, false, false, true, 0, 0, &use) == WCHK_SECURE_DL);
    CHECK(write_check(true, true, true, true, 4u << 20, 0, &use) == WCHK_SECURE_DL);
    CHECK(write_check(false, true, true, true, 4u << 20, 0, &use) == WCHK_OK);    /* not known: an ESP32 */
    CHECK(write_check(true, false, false, false, 0, 0, &use) == WCHK_SIZE_UNKNOWN);
    CHECK(write_check(false, false, false, false, 0, 0, &use) == WCHK_SIZE_UNKNOWN);
    CHECK(write_check(true, false, false, false, 0, 2u << 20, &use) == WCHK_OK && use == (2u << 20));
    CHECK(strcmp(wcheck_text(WCHK_FLASH_ENC), "?") != 0);
    DONE("test_imgrules");
}
