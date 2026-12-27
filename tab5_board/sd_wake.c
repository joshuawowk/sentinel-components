/*
 * A card in SPI mode that an app left in the middle of a multi-block write (CMD25) answers nothing in the next app: a
 * restart does not cut its power, and it still waits for the rest of a data block, or for the next block or the stop
 * token. Every command counts as data to it. Seen on a Tab5 on 2026-12-27; these steps brought it back without a power cut.
 *
 * What the filler does to the card's data. An open block is filled up with 0xFF, its CRC included:
 *   - CRC checking is on after a mount by ESP-IDF (CMD59 in sdmmc_card_init()), so also after ours: the card rejects the
 *     block for its CRC (1 in 65,536 would pass) and the sector is not programmed.
 *   - Left by other software with CRC checking off, the card would program that one sector with a tail of 0xFF. It was
 *     about to be overwritten by the write that was cut off, so its old content was given up already. And it is no new
 *     risk: any mount attempt fills the same block with the bytes of its commands.
 * So the filler is sent only once CMD0 alone has gone unanswered, and never more than one block of it.
 */
#include "sd_wake.h"
#include <stdbool.h>
#include <stdint.h>

#define BLOCK_BYTES (512 + 2 + 2)       /* data, CRC, and the response wherever its bits fall */
#define BUSY_MS     500                 /* the longest a card may program */

static uint8_t xfer(const sd_wake_pins_t *p, uint8_t v)
{
    uint8_t r = 0;
    for (int i = 7; i >= 0; i--) {
        p->mosi((v >> i) & 1);
        p->wait_us(2);
        p->clk(1);
        r = (uint8_t)((r << 1) | (p->miso() & 1));
        p->wait_us(2);
        p->clk(0);
    }
    return r;
}

static void select_card(const sd_wake_pins_t *p, bool on)
{
    p->mosi(1);
    p->cs(!on);
    p->wait_us(2);
}

static bool cmd0(const sd_wake_pins_t *p)
{
    static const uint8_t frame[6] = {0x40, 0, 0, 0, 0, 0x95};
    for (int t = 0; t < 3; t++) {
        select_card(p, false);
        for (int i = 0; i < 10; i++) {
            xfer(p, 0xFF);
        }
        select_card(p, true);
        for (int i = 0; i < 6; i++) {
            xfer(p, frame[i]);
        }
        bool ok = false;
        for (int i = 0; i < 9 && !ok; i++) {
            ok = xfer(p, 0xFF) == 0x01;
        }
        select_card(p, false);
        xfer(p, 0xFF);                  /* the card lets go of its data line with a clock */
        if (ok) {
            return true;
        }
        p->wait_us(1000);
    }
    return false;
}

static bool wait_ready(const sd_wake_pins_t *p)
{
    int high = 0;
    for (int ms = 0; ms < BUSY_MS; ) {
        if (xfer(p, 0xFF) == 0xFF) {
            if (++high == 2) {
                return true;
            }
        } else {
            high = 0;
            p->wait_us(1000);
            ms++;
        }
    }
    return false;
}

sd_wake_t sd_wake(const sd_wake_pins_t *p)
{
    if (cmd0(p)) {
        return SD_WAKE_PLAIN;
    }
    select_card(p, true);
    for (int i = 0; i < BLOCK_BYTES && xfer(p, 0xFF) == 0xFF; i++) {
    }
    bool ready = wait_ready(p);
    if (ready) {
        xfer(p, 0xFD);                  /* stop token: no more blocks */
        xfer(p, 0xFF);
        ready = wait_ready(p);
    }
    select_card(p, false);
    return ready && cmd0(p) ? SD_WAKE_ENDED : SD_WAKE_SILENT;
}
