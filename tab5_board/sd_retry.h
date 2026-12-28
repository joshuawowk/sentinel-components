/*
 * Block transfers of an SD card in SPI mode that fail are made again, and a failed write stays failed. The logic, without the
 * hardware; sd_retry.c puts it round the card's transactions. Two causes, both seen on a Tab5:
 *   - Want of memory (sentinel-bootloader issue 201). ESP-IDF's driver allocates a small DMA buffer for almost every transfer of a
 *     sector, so a moment's shortage of internal RAM fails it.
 *   - A bit lost or won on the bus, under load from Wi-Fi (many TLS connections). Everything after it is shifted.
 * In both the driver gives up in the middle of the blocks and leaves the card there: after a read it goes on sending,
 * after a write it takes every command for data. Then it answers nothing until the next start. So the card is brought
 * out of the transfer first. The same blocks are read or written again, so a repeat changes nothing.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifndef SD_RETRY_MS
#define SD_RETRY_MS       2000    /* how long a transfer waits for memory; 0: not at all */
#endif
#define SD_RETRY_STEP_MS  20

typedef struct {
    int (*run)(void *ctx);          /* the card transaction: 0, or an error */
    void (*stop)(void *ctx);        /* end what the card may still be sending (CMD12) */
    void (*wait)(void *ctx);        /* SD_RETRY_STEP_MS */
    int64_t (*now_ms)(void *ctx);
} sd_retry_ops_t;

/* What may be made again: the two block reads (CMD17, CMD18) and the status (CMD13, which moves no data; with data the
 * same number is another command). The driver asks for the status after each write, and a failed answer fails the write.
 * Never a write as a whole: a card left in the middle of one takes a repeated command for data. sd_retry_write() ends the
 * write first. */
static inline bool sd_retry_is_read(uint32_t opcode, uint32_t datalen)
{
    return opcode == 17 || opcode == 18 || (opcode == 13 && datalen == 0);
}

#define SD_RETRY_TRIES    4       /* in all, when it was not memory */
#define SD_RETRY_OTHER_MS 1000    /* and none after this: a card that was pulled out answers nothing */

/*
 * Run a transaction and, when it is a read or the status, run it again after a failure: for want of memory until it
 * works or SD_RETRY_MS are over, for another error up to SD_RETRY_TRIES times. Returns 0, or the first error. Once
 * memory has failed a read, any later error is repeated as long. A block read that failed for good is stopped too: the
 * card may still be sending, and would spoil what comes next.
 */
static inline int sd_retry(const sd_retry_ops_t *ops, void *ctx, uint32_t opcode, uint32_t datalen, int no_mem)
{
    const int64_t start = ops->now_ms(ctx);
    const int first = ops->run(ctx);
    if (first == 0 || !sd_retry_is_read(opcode, datalen)) {
        return first;
    }
    const int64_t end = first == no_mem ? ops->now_ms(ctx) + SD_RETRY_MS : start + SD_RETRY_OTHER_MS;
    int err = first, tries = 1;
    while (err != 0 && ops->now_ms(ctx) < end && (first == no_mem || tries < SD_RETRY_TRIES)) {
        ops->wait(ctx);
        if (datalen) {
            ops->stop(ctx);
        }
        err = ops->run(ctx);
        tries++;
    }
    if (err != 0 && datalen) {
        ops->stop(ctx);
    }
    return err == 0 ? 0 : first;
}

/* The status that tells whether a write worked (CMD13). Asked once: reading it clears the card's error bits, so after a
 * damaged answer a second, clean one says nothing about the write. The caller then writes the blocks again. Only for want
 * of memory is it asked again, as the question was not sent. Returns 0, or the last error. */
static inline int sd_retry_status(const sd_retry_ops_t *ops, void *ctx, int no_mem)
{
    int err = ops->run(ctx);
    const int64_t end = ops->now_ms(ctx) + SD_RETRY_MS;
    while (err == no_mem && ops->now_ms(ctx) < end) {
        ops->wait(ctx);
        err = ops->run(ctx);
    }
    return err;
}

/* The same for a write: `stop` ends what the card still waits for (sd_write_end()). A write that ran out of memory
 * has waited for it already, transfer by transfer, and is not repeated, but the card is brought out of it too. The time
 * limit starts with the first bus error: that wait does not count. */
static inline int sd_retry_write(const sd_retry_ops_t *ops, void *ctx, int no_mem)
{
    const int first = ops->run(ctx);
    const int64_t end = ops->now_ms(ctx) + SD_RETRY_OTHER_MS;
    int err = first;
    for (int tries = 1; err != 0; tries++) {
        ops->stop(ctx);             /* after the last try too: only this write is to fail, not the card */
        if (err == no_mem || tries >= SD_RETRY_TRIES || ops->now_ms(ctx) >= end) {
            break;
        }
        err = ops->run(ctx);
    }
    return err == 0 ? 0 : err == no_mem ? no_mem : first;
}

/*
 * Writes (CMD24, CMD25). The driver sends a write as many small transfers, and gives up when one gets no memory. A
 * transfer that got no memory has sent nothing, and the card waits for as long as the clock stands still. So that
 * transfer is made again; and when memory stays short, sd_write_end() brings the card out of the write.
 */
static inline bool sd_retry_is_write(uint32_t opcode, uint32_t datalen)
{
    return (opcode == 24 || opcode == 25) && datalen > 0;
}

#define SD_WRITE_BURST   64       /* bytes of one transfer below */
#define SD_WRITE_FILL    ((512 + 2 + 2 + SD_WRITE_BURST - 1) / SD_WRITE_BURST)
#define SD_WRITE_BUSY_MS 500      /* the longest a card may program */

typedef struct {
    int (*burst)(void *ctx, uint8_t first, uint8_t *last);      /* send `first` and 0xFF to the end; the last byte read */
    void (*wait)(void *ctx);        /* SD_RETRY_STEP_MS */
    int64_t (*now_ms)(void *ctx);
} sd_write_ops_t;

static inline bool sd_write_ready(const sd_write_ops_t *ops, void *ctx)
{
    const int64_t end = ops->now_ms(ctx) + SD_WRITE_BUSY_MS;
    while (true) {
        uint8_t last = 0;
        if (ops->burst(ctx, 0xFF, &last) != 0) {
            return false;
        }
        if (last == 0xFF) {
            return true;
        }
        if (ops->now_ms(ctx) >= end) {
            return false;
        }
        ops->wait(ctx);
    }
}

/* Fill an open block up with 0xFF, its CRC too (the card refuses it for that and keeps the sector as it was), then the
 * stop token. The card is selected. True: it is ready for commands again. */
static inline bool sd_write_end(const sd_write_ops_t *ops, void *ctx)
{
    uint8_t last;
    for (int i = 0; i < SD_WRITE_FILL; i++) {
        if (ops->burst(ctx, 0xFF, &last) != 0) {
            return false;
        }
    }
    return sd_write_ready(ops, ctx) && ops->burst(ctx, 0xFD, &last) == 0 && sd_write_ready(ops, ctx);
}

/*
 * A write that failed stays failed, over SPI and over SDMMC. When CMD25 fails, sdmmc_write_sectors_dma() of ESP-IDF 6.1
 * and 6.1.1 (espressif/esp-idf issue 19167) asks the card how many blocks it wrote (ACMD22) and stores that command's
 * result over the error. When the card answers,
 * the write is reported as done, and FatFs goes on with old sectors in the file. So each command's result is noted here
 * during a call of sdmmc_write_sectors(), and an error among the writes is the call's result, whatever the driver says.
 * SDMMC's driver returns 0 for an error of the command or its data (CRC, time-out) and leaves it in the command.
 */
typedef struct {
    int err;                        /* the first write command that failed; 0: none */
} sd_keep_t;

static inline void sd_keep_note(sd_keep_t *k, uint32_t opcode, uint32_t datalen, int err, int cmd_error)
{
    err = err ? err : cmd_error;
    if (err != 0 && k->err == 0 && sd_retry_is_write(opcode, datalen)) {
        k->err = err;
    }
}

static inline int sd_keep_result(const sd_keep_t *k, int driver)
{
    return driver != 0 ? driver : k->err;
}

/*
 * The status (CMD13) of a card in SD mode after a write. ESP-IDF looks only at whether the card is ready, but some errors
 * are reported nowhere else, and reading clears them. Bits 30 and 29: address and length; 26: write protection; 21, 20 and
 * 19: ECC, controller, other. Not bit 31, "out of range": a card may set it for reading ahead at its end, and the driver
 * checks the range itself. Not bits 23 and 22, which are about the command before.
 */
#define SD_STATUS_FAILED ((1u << 30) | (1u << 29) | (1u << 26) | (1u << 21) | (1u << 20) | (1u << 19))

static inline bool sd_status_failed(uint32_t r1)
{
    return (r1 & SD_STATUS_FAILED) != 0;
}
