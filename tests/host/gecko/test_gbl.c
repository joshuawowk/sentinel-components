/* sapp_gecko's .gbl parser: good files, every cut, bad CRC, refused kinds, impossible lengths, metadata. */
#include <stdlib.h>
#include "gbl_build.h"
#include "../t.h"

static img_t img;

static gecko_gbl_err_t parse(gecko_gbl_t *g, const uint8_t *d, uint32_t n, uint32_t piece)
{
    gecko_gbl_init(g);
    for (uint32_t off = 0; off < n; off += piece) {
        uint32_t take = n - off < piece ? n - off : piece;
        uint8_t *copy = malloc(take);   /* its own block, so ASan sees a read past the piece */
        memcpy(copy, d + off, take);
        gecko_gbl_feed(g, copy, take);
        free(copy);
    }
    return gecko_gbl_finish(g);
}

static const char META[] = "{\"baudrate\": 460800, \"ezsp_version\": \"7.5.1.0\", \"fw_type\": \"zigbee_ncp\", "
                           "\"fw_variant\": null, \"metadata_version\": 2, \"sdk_version\": \"4.5.0\", \"x\": [1, {\"y\": \"}\"}]}";

static void good(const char *meta, uint32_t meta_len)
{
    uint32_t app[7] = {1, 5, 0};
    img_start(&img, 0);
    tag(&img, 0xF40A0AF4, app, 28);
    img_prog(&img, 0x08006000, 3000);
    if (meta) {
        tag(&img, 0xF60808F6, meta, meta_len);
    }
    img_end(&img);
    img.b[img.n++] = 0xFF;
}

static int mem_read(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
    (void)ctx;
    size_t n = len < 100 ? len : 100;   /* short reads */
    memcpy(buf, img.b + off, n);
    return (int)n;
}

static int bad_read(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
    (void)ctx; (void)off; (void)buf; (void)len;
    return -1;
}

int main(void)
{
    static gecko_gbl_t g;
    CHECK(gecko_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926);

    good(META, sizeof META - 1);
    for (uint32_t piece = 1; piece < 40; piece += (piece < 10 ? 1 : 7)) {
        CHECK(parse(&g, img.b, img.n, piece) == GECKO_GBL_OK);
    }
    CHECK(g.info.has_application && !g.info.has_bootloader && !g.info.has_secure_engine);
    CHECK(g.info.has_address && g.info.flash_address == 0x08006000);
    CHECK(g.info.has_app_info && g.info.app_type == 1 && g.info.app_version == 5);
    CHECK(g.info.meta == GECKO_META_OK && g.info.baudrate == 460800 && g.info.size == img.n);
    CHECK(!strcmp(g.info.fw_type, "zigbee_ncp") && !strcmp(g.info.fw_version, "7.5.1.0"));
    CHECK(!strcmp(g.info.sdk_version, "4.5.0") && gecko_gbl_refusal(&g.info) == GECKO_REFUSE_NONE);
    gecko_file_t f = {mem_read, NULL, img.n};
    uint32_t crc = 0;
    CHECK(gecko_gbl_check_file(&g, &f, &crc) == GECKO_GBL_OK && crc == gecko_crc32(0, img.b, img.n));
    f.read_at = bad_read;
    CHECK(gecko_gbl_check_file(&g, &f, NULL) == GECKO_GBL_READ_ERROR);

    /* cut at every length: never good (the last byte is padding) */
    for (uint32_t n = 0; n < img.n - 1; n++) {
        gecko_gbl_err_t e = parse(&g, img.b, n, 64);
        CHECK(e == (n < 8 ? GECKO_GBL_NOT_GBL : GECKO_GBL_TRUNCATED));
    }
    img.b[500] ^= 1;
    CHECK(parse(&g, img.b, img.n, 100) == GECKO_GBL_BAD_CRC);
    img.b[500] ^= 1;
    img.b[img.n - 1] = 'x';
    CHECK(parse(&g, img.b, img.n, 100) == GECKO_GBL_TRAILING_DATA);
    img.b[0] ^= 1;
    CHECK(parse(&g, img.b, img.n, 100) == GECKO_GBL_NOT_GBL);

    /* lengths that cannot be right, including ones that would wrap an offset */
    static const uint32_t bad[] = {0xFFFFFFFF, 0xFFFFFFF8, 0x80000000, GECKO_GBL_MAX_FILE + 1};
    for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) {
        img_start(&img, 0);
        put32(&img, 0xFD0303FD);
        put32(&img, bad[k]);
        put32(&img, 0);
        CHECK(parse(&g, img.b, img.n, 3) == GECKO_GBL_BAD_LENGTH);
    }
    img_start(&img, 0);
    put32(&img, 0xFD0303FD);
    put32(&img, GECKO_GBL_MAX_FILE);
    CHECK(parse(&g, img.b, img.n, 3) == GECKO_GBL_TRUNCATED);
    img_start(&img, 0);
    tag(&img, 0xFC0404FC, "12345678", 8);
    CHECK(parse(&g, img.b, img.n, 3) == GECKO_GBL_BAD_LENGTH);
    img_start(&img, 0);
    tag(&img, 0xFD0303FD, "ab", 2);
    img_end(&img);
    CHECK(parse(&g, img.b, img.n, 3) == GECKO_GBL_BAD_LENGTH);

    /* refused kinds */
    static const struct { uint32_t id; gecko_refuse_t why; } kinds[] = {
        {0xF50909F5, GECKO_REFUSE_BOOTLOADER}, {0x5EA617EB, GECKO_REFUSE_SECURE_ENGINE},
        {0xF90707F9, GECKO_REFUSE_ENCRYPTED}, {0xF80A0AF8, GECKO_REFUSE_DELTA},
    };
    for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        for (int with_app = 0; with_app < 2; with_app++) {
            img_start(&img, 0);
            tag(&img, kinds[k].id, "0123456789ab", 12);
            if (with_app) {
                img_prog(&img, 0x4000, 16);
            }
            img_end(&img);
            CHECK(parse(&g, img.b, img.n, 5) == GECKO_GBL_OK && gecko_gbl_refusal(&g.info) == kinds[k].why);
        }
    }
    img_start(&img, 1);                 /* the header's encryption flag */
    img_prog(&img, 0x4000, 16);
    img_end(&img);
    CHECK(parse(&g, img.b, img.n, 5) == GECKO_GBL_OK && gecko_gbl_refusal(&g.info) == GECKO_REFUSE_ENCRYPTED);
    img_start(&img, 0);
    img_end(&img);
    CHECK(parse(&g, img.b, img.n, 5) == GECKO_GBL_OK && gecko_gbl_refusal(&g.info) == GECKO_REFUSE_NO_APPLICATION);

    /* an unknown tag is refused; no metadata is fine */
    img_start(&img, 0);
    tag(&img, 0x12345678, "??", 2);
    tag(&img, 0xABCDABCD, NULL, 0);
    img_prog(&img, 0x4000, 16);
    img_end(&img);
    CHECK(parse(&g, img.b, img.n, 5) == GECKO_GBL_OK && g.info.unknown_tags == 2);
    CHECK(g.info.first_unknown_tag == 0x12345678 && g.info.meta == GECKO_META_ABSENT);
    CHECK(gecko_gbl_refusal(&g.info) == GECKO_REFUSE_UNKNOWN_TAG);
    static const struct { uint32_t at; bool ok; } addr[] = {
        {0, false}, {0x3FFF, false}, {0x4000, true}, {0x08000000, false}, {0x08005FFF, false},
        {0x08006000, true}, {0x0FE00000, false},
    };
    for (size_t k = 0; k < sizeof addr / sizeof addr[0]; k++) {
        img_start(&img, 0);
        img_prog(&img, 0x08006000, 16);
        img_prog(&img, addr[k].at, 16);
        img_end(&img);
        CHECK(parse(&g, img.b, img.n, 5) == GECKO_GBL_OK);
        CHECK(gecko_gbl_refusal(&g.info) == (addr[k].ok ? GECKO_REFUSE_NONE : GECKO_REFUSE_ADDRESS));
    }

    /* damaged metadata leaves the file usable and the fields empty */
    static const char *const damaged[] = {"", "{", "[]", "{\"fw_type\": \"a\"", "{\"fw_type\": \"a\"} x",
                                          "{\"fw_type\" \"a\"}", "{\"fw_type\": }", "{\"a\": [1}", "{\"a\": \"\\u1\"}",
                                          "{\"fw_type\": \"a\",}"};
    for (size_t k = 0; k < sizeof damaged / sizeof damaged[0]; k++) {
        good(damaged[k], (uint32_t)strlen(damaged[k]));
        CHECK(parse(&g, img.b, img.n, 9) == GECKO_GBL_OK && g.info.meta == GECKO_META_BAD && !g.info.fw_type[0]);
    }
    static char huge[GECKO_GBL_MAX_META + 10];
    memset(huge, ' ', sizeof huge);
    huge[0] = '{';
    huge[sizeof huge - 1] = '}';
    good(huge, sizeof huge);
    CHECK(parse(&g, img.b, img.n, 9) == GECKO_GBL_OK && g.info.meta == GECKO_META_BAD);
    char longv[200] = "{\"fw_type\": \"\x01\"}";
    good(longv, (uint32_t)strlen(longv));
    CHECK(parse(&g, img.b, img.n, 9) == GECKO_GBL_OK && g.info.meta == GECKO_META_BAD);
    snprintf(longv, sizeof longv, "{\"fw_type\": \"%0100d\\n\xc3\"}", 0);
    good(longv, (uint32_t)strlen(longv));
    CHECK(parse(&g, img.b, img.n, 9) == GECKO_GBL_OK && strlen(g.info.fw_type) == sizeof g.info.fw_type - 1);

    /* random damage: whatever comes out, no bad access */
    srand(1);
    for (int k = 0; k < 3000; k++) {
        good(META, sizeof META - 1);
        for (int m = rand() % 4; m >= 0; m--) {
            uint32_t at = (uint32_t)rand() % (m ? img.n : 80);
            img.b[at] = (uint8_t)rand();
        }
        parse(&g, img.b, (uint32_t)rand() % (img.n + 1), 1 + (uint32_t)rand() % 700);
    }
    return DONE();
}
