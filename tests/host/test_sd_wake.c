/* tab5_board/sd_wake.c against a model of a card in SPI mode, with the states an app can leave it in. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "../../tab5_board/sd_wake.h"
#include "t.h"

static enum { IDLE, NEXT_BLOCK, IN_BLOCK, READING, ABSENT, STUCK_BUSY } s_st;
static int s_left, s_busy, s_programmed, s_rejected, s_stops, s_fill, s_cmd0s;
static bool s_crc_on;
static int s_clk, s_mosi, s_cs, s_bit, s_out_bit;
static uint8_t s_in, s_out, s_reply;
static uint8_t s_frame[6];
static int s_n;

static void take(uint8_t v)
{
    if (s_busy || s_st == ABSENT || s_st == STUCK_BUSY) {
        return;
    }
    if (s_st == IN_BLOCK) {
        s_fill++;
        if (--s_left == 0) {
            *(s_crc_on ? &s_rejected : &s_programmed) += 1;
            s_reply = s_crc_on ? 0xEB : 0xE5;
            s_busy = 3;
            s_st = NEXT_BLOCK;
        }
        return;
    }
    if (s_st == NEXT_BLOCK) {
        CHECK(v != 0xFC && v != 0xFE);
        if (v == 0xFD) {
            s_stops++;
            s_busy = 3;
            s_st = IDLE;
        }
        return;
    }
    if (!s_n && (v & 0xC0) != 0x40) {
        return;
    }
    s_frame[s_n++] = v;
    if (s_n == 6) {
        s_n = 0;
        CHECK(!memcmp(s_frame, "\x40\0\0\0\0\x95", 6));      /* no other command is ever sent */
        s_cmd0s++;
        s_reply = 0x01;
    }
}

static void clk(int v)
{
    if (v && !s_clk && !s_cs) {
        if (!s_bit) {
            s_out = s_reply != 0xFF ? s_reply : s_busy || s_st == STUCK_BUSY ? 0x00 : 0xFF;
            if (s_reply == 0xFF && s_busy) {
                s_busy--;
            }
            s_reply = 0xFF;
        }
        s_out_bit = (s_out >> (7 - s_bit)) & 1;
        s_in = (uint8_t)(s_in << 1 | s_mosi);
        if (++s_bit == 8) {
            s_bit = 0;
            take(s_in);
        }
    }
    s_clk = v;
}
static void mosi(int v) { s_mosi = v; }
static void cs(int v) { s_cs = v; s_bit = 0; s_n = 0; }
static int miso(void) { return s_cs || s_st == ABSENT ? 1 : s_out_bit; }
static long s_us;
static void wait_us(int us) { s_us += us; }

static sd_wake_t run(int st, int left, bool crc_on)
{
    static const sd_wake_pins_t pins = {clk, mosi, cs, miso, wait_us};
    s_st = st;
    s_left = left;
    s_crc_on = crc_on;
    s_busy = s_programmed = s_rejected = s_stops = s_fill = s_cmd0s = s_n = s_bit = 0;
    s_reply = 0xFF;
    s_cs = 1;
    s_us = 0;
    return sd_wake(&pins);
}

int main(void)
{
    CHECK(run(IDLE, 0, true) == SD_WAKE_PLAIN);
    CHECK(s_cmd0s == 1 && s_stops == 0);            /* a card that answers gets nothing else */
    CHECK(run(NEXT_BLOCK, 0, true) == SD_WAKE_ENDED);
    CHECK(s_stops == 1 && s_programmed == 0);
    /* every place inside a block, the last byte of its CRC included */
    for (int left = 1; left <= 514; left++) {
        CHECK(run(IN_BLOCK, left, true) == SD_WAKE_ENDED);
        CHECK(s_rejected == 1 && s_programmed == 0 && s_stops == 1 && s_fill == left);
    }
    CHECK(run(IN_BLOCK, 300, false) == SD_WAKE_ENDED);
    CHECK(s_programmed == 1 && s_stops == 1);       /* CRC checking off: that one sector, and no second one */
    CHECK(run(ABSENT, 0, true) == SD_WAKE_SILENT);
    CHECK(s_us < 60 * 1000);                        /* no card: no long wait */
    printf("no card: %ld ms\n", s_us / 1000);
    CHECK(run(STUCK_BUSY, 0, true) == SD_WAKE_SILENT);
    CHECK(s_us < 700 * 1000);
    return DONE();
}
