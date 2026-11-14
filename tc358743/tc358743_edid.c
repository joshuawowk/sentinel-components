#include <string.h>
#include "tc358743_edid.h"

/* A detailed timing descriptor (18 bytes). Sizes in pixels/lines, clock in 10 kHz units. */
static void dtd(uint8_t *d, uint16_t clk10k, uint16_t ha, uint16_t hb, uint16_t va, uint16_t vb, uint16_t hfp,
                uint16_t hsw, uint8_t vfp, uint8_t vsw)
{
    d[0] = (uint8_t)clk10k;
    d[1] = (uint8_t)(clk10k >> 8);
    d[2] = (uint8_t)ha;
    d[3] = (uint8_t)hb;
    d[4] = (uint8_t)(((ha >> 8) & 0x0F) << 4 | ((hb >> 8) & 0x0F));
    d[5] = (uint8_t)va;
    d[6] = (uint8_t)vb;
    d[7] = (uint8_t)(((va >> 8) & 0x0F) << 4 | ((vb >> 8) & 0x0F));
    d[8] = (uint8_t)hfp;
    d[9] = (uint8_t)hsw;
    d[10] = (uint8_t)((vfp & 0x0F) << 4 | (vsw & 0x0F));
    d[11] = (uint8_t)(((hfp >> 8) & 3) << 6 | ((hsw >> 8) & 3) << 4 | ((vfp >> 4) & 3) << 2 | ((vsw >> 4) & 3));
    /* 16:9, 800 x 450 mm */
    d[12] = 800 & 0xFF;
    d[13] = 450 & 0xFF;
    d[14] = (uint8_t)((800 >> 8) << 4 | (450 >> 8));
    d[15] = 0;
    d[16] = 0;
    d[17] = 0x1E;       /* digital separate sync, +hsync, +vsync */
}

static void checksum(uint8_t *block)
{
    uint8_t sum = 0;
    for (int i = 0; i < 127; i++) {
        sum = (uint8_t)(sum + block[i]);
    }
    block[127] = (uint8_t)(0x100 - sum);
}

size_t tc358743_build_edid(uint8_t out[256], const char *name)
{
    memset(out, 0, 256);
    uint8_t *b = out;
    static const uint8_t header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    memcpy(b, header, 8);
    /* manufacturer "SNT": three 5-bit letters, big-endian */
    uint16_t mfr = (uint16_t)((('S' - 'A' + 1) << 10) | (('N' - 'A' + 1) << 5) | ('T' - 'A' + 1));
    b[8] = (uint8_t)(mfr >> 8);
    b[9] = (uint8_t)mfr;
    b[10] = 0x43;       /* product 0x4B43 */
    b[11] = 0x4B;
    b[16] = 1;          /* week */
    b[17] = 2026 - 1990;
    b[18] = 1;          /* EDID 1.3 */
    b[19] = 3;
    b[20] = 0x80;       /* digital input */
    b[21] = 80;         /* 80 x 45 cm */
    b[22] = 45;
    b[23] = 120;        /* gamma 2.2 */
    b[24] = 0x0E;       /* RGB + YCbCr 4:4:4, sRGB, preferred timing is the first descriptor */
    static const uint8_t chroma[10] = {0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54};   /* sRGB */
    memcpy(b + 25, chroma, 10);
    b[35] = 0x21;       /* 640x480@60, 800x600@60 */
    b[36] = 0x08;       /* 1024x768@60 */
    b[37] = 0x00;
    b[38] = 0x81;       /* standard timing 1280x720@60 */
    b[39] = 0xC0;
    for (int i = 40; i < 54; i += 2) {
        b[i] = 0x01;
        b[i + 1] = 0x01;
    }
    dtd(b + 54, 14850, 1920, 720, 1080, 45, 528, 44, 4, 5);    /* 1080p50 (CEA VIC 31) */
    dtd(b + 72, 7425, 1280, 370, 720, 30, 110, 40, 5, 5);      /* 720p60 (VIC 4) */
    /* display name */
    uint8_t *n = b + 90;
    n[3] = 0xFC;
    size_t len = strlen(name);
    if (len > 12) {
        len = 12;
    }
    for (size_t i = 0; i < 13; i++) {
        n[5 + i] = i < len ? (uint8_t)name[i] : (i == len ? 0x0A : 0x20);
    }
    /* range limits: 24-75 Hz, 15-80 kHz, 160 MHz */
    uint8_t *r = b + 108;
    r[3] = 0xFD;
    r[5] = 24;
    r[6] = 75;
    r[7] = 15;
    r[8] = 80;
    r[9] = 16;
    r[10] = 0x00;
    r[11] = 0x0A;
    memset(r + 12, 0x20, 6);
    b[126] = 1;         /* one extension block */
    checksum(b);

    /* CEA-861 extension */
    uint8_t *e = out + 128;
    e[0] = 0x02;
    e[1] = 0x03;
    e[3] = 0xB1;        /* IT underscanned, YCbCr 4:4:4 and 4:2:2, no basic audio, 1 native mode */
    int p = 4;
    static const uint8_t vics[] = {31, 34, 33, 4, 19, 3};   /* 1080p50, 30, 25; 720p60, 50; 480p60 */
    e[p++] = (uint8_t)(2 << 5 | sizeof(vics));
    memcpy(e + p, vics, sizeof(vics));
    p += sizeof(vics);
    /* HDMI vendor-specific data block: IEEE OUI 00-0C-03, physical address 1.0.0.0 */
    e[p++] = 3 << 5 | 5;
    e[p++] = 0x03;
    e[p++] = 0x0C;
    e[p++] = 0x00;
    e[p++] = 0x10;
    e[p++] = 0x00;
    /* Video capability data block: RGB and YCC quantization selectable, IT and CE content
     * always underscanned (a capture card shows every pixel) */
    e[p++] = 7 << 5 | 2;
    e[p++] = 0x00;
    e[p++] = 0xCA;
    e[2] = (uint8_t)p;  /* detailed timings would start here: none */
    checksum(e);
    return 256;
}
