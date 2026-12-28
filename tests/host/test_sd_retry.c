/* sd_retry.h: block transfers of the card that fail are made again, and a failed write stays failed. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sd_retry.h"
#include "t.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

#define NO_MEM 0x101
#define TIMEOUT 0x107

/* A card: the first `fails` runs fail with `first`, the next `after` with `then`. A block read (datalen > 0) left
 * unfinished keeps the card sending until it is told to stop. */
typedef struct {
    int fails, first, after, then;
    bool sending, data;
    int runs, stops, waits;
    int64_t ms, takes_ms;
} card_t;

static int run(void *ctx)
{
    card_t *c = ctx;
    c->runs++;
    c->ms += c->takes_ms;
    if (c->sending) {
        return TIMEOUT;
    }
    if (c->fails > 0 || c->after > 0) {
        int e = c->fails > 0 ? c->first : c->then;
        c->fails > 0 ? c->fails-- : c->after--;
        c->sending = c->data;           /* the worst case: the failure came in the middle of the blocks */
        return e;
    }
    return 0;
}

static void stop(void *ctx)
{
    card_t *c = ctx;
    c->stops++;
    c->sending = false;
}

static void wait_step(void *ctx)
{
    card_t *c = ctx;
    c->waits++;
    c->ms += SD_RETRY_STEP_MS;
}

static int64_t now_ms(void *ctx) { return ((card_t *)ctx)->ms; }

static const sd_retry_ops_t ops = {run, stop, wait_step, now_ms};

static int go(card_t *c, uint32_t opcode, uint32_t datalen)
{
    c->data = datalen != 0;
    return sd_retry(&ops, c, opcode, datalen, NO_MEM);
}

/* A card in SPI mode that a write left somewhere: what it makes of the bytes it is sent. */
typedef struct {
    enum { IDLE, TOKEN, BLOCK } at;     /* takes commands; waits for a token; `left` bytes of a block to come */
    bool multi, crc_bad;
    int left, busy, programmed, fail_after, bursts;
    int64_t ms;
} spi_card_t;

static uint8_t spi_byte(spi_card_t *c, uint8_t v)
{
    if (c->busy > 0) {
        return 0x00;
    }
    if (c->at == BLOCK) {
        if (--c->left == 0) {
            c->programmed += !c->crc_bad;       /* 0xFFFF is not the CRC of what came before */
            c->at = c->multi ? TOKEN : IDLE;
            c->busy = 3;
            return 0xEB;                        /* CRC error */
        }
    } else if (c->at == TOKEN && v != 0xFF) {
        c->at = v == 0xFD ? IDLE : BLOCK;
        c->left = 514;
        c->busy = v == 0xFD ? 2 : 0;
    }
    return 0xFF;
}

static int burst(void *ctx, uint8_t first, uint8_t *last)
{
    spi_card_t *c = ctx;
    if (++c->bursts == c->fail_after) {
        return TIMEOUT;
    }
    for (int i = 0; i < SD_WRITE_BURST; i++) {
        *last = spi_byte(c, i ? 0xFF : first);
    }
    return 0;
}

static void spi_wait(void *ctx)
{
    spi_card_t *c = ctx;
    c->ms += SD_RETRY_STEP_MS;
    c->busy -= c->busy > 0 && c->busy < 1000;
}

static int64_t spi_now(void *ctx) { return ((spi_card_t *)ctx)->ms; }

static void writes(void)
{
    static const sd_write_ops_t w = {burst, spi_wait, spi_now};
    CHECK(sd_retry_is_write(24, 512) && sd_retry_is_write(25, 1024));
    CHECK(!sd_retry_is_write(25, 0) && !sd_retry_is_write(18, 1024) && !sd_retry_is_write(13, 0));
    /* Wherever in the block the write was cut off, the card takes commands again and the block is not programmed. */
    for (int multi = 0; multi < 2; multi++) {
        for (int left = 1; left <= 514; left++) {
            spi_card_t c = {.at = BLOCK, .multi = multi, .crc_bad = true, .left = left};
            CHECK(sd_write_end(&w, &c));
            CHECK(c.at == IDLE && c.programmed == 0 && c.busy == 0);
        }
    }
    spi_card_t c = {.at = TOKEN, .multi = true, .crc_bad = true};     /* between two blocks */
    CHECK(sd_write_end(&w, &c) && c.at == IDLE);
    c = (spi_card_t){.at = IDLE};                                       /* its write was over */
    CHECK(sd_write_end(&w, &c) && c.at == IDLE);
    c = (spi_card_t){.at = TOKEN, .multi = true, .busy = 1000};       /* busy for ever: it ends */
    CHECK(!sd_write_end(&w, &c) && c.ms <= SD_WRITE_BUSY_MS + SD_RETRY_STEP_MS);
    c = (spi_card_t){.at = TOKEN, .multi = true, .fail_after = 4};    /* the driver fails */
    CHECK(!sd_write_end(&w, &c));
}

/*
 * A write as ESP-IDF 6.1's sdmmc_write_sectors_dma() makes it: when CMD25 fails, the result of ACMD22 (how many blocks
 * were written) takes the error's place.
 */
typedef struct {
    bool spi;
    card_t card;
    sd_keep_t keep;
    int count_fails;                    /* what ACMD22 returns */
} host_t;

static int host_do(host_t *h, uint32_t opcode, uint32_t datalen)
{
    int err, in_cmd = 0;
    if (h->spi && sd_retry_is_write(opcode, datalen)) {
        err = sd_retry_write(&ops, &h->card, NO_MEM);
    } else if (opcode == 25) {
        err = 0;
        in_cmd = run(&h->card);         /* SD mode: one try. The driver leaves the error in the command and returns 0 */
        h->card.sending = false;
    } else {
        err = h->card.sending ? TIMEOUT : opcode == 22 ? h->count_fails : 0;
    }
    sd_keep_note(&h->keep, opcode, datalen, err, in_cmd);
    return err ? err : in_cmd;          /* sdmmc_send_cmd() */
}

static int idf_write(host_t *h)
{
    int err = host_do(h, 25, 4096);
    host_do(h, 13, 0);
    if (err != 0) {
        err = host_do(h, 55, 0);
        err = err ? err : host_do(h, 22, 4);
    }
    return err;
}

static void kept(void)
{
    enum { CRC = 0x109, WRITE_ERROR = -1 };
    for (int spi = 0; spi < 2; spi++) {
        const int why[] = {NO_MEM, CRC, WRITE_ERROR};   /* no memory for too long; the bus, each time; the card says so */
        for (int i = 0; i < 3; i++) {
            host_t h = {.spi = spi, .card = {.fails = 100, .first = why[i], .data = true}};
            const int driver = idf_write(&h);
            CHECK_EQ(driver, 0);                        /* the driver's fault: the error is gone */
            CHECK_EQ(sd_keep_result(&h.keep, driver), why[i]);
        }
        host_t h = {.spi = spi, .card = {.data = true}};
        CHECK_EQ(sd_keep_result(&h.keep, idf_write(&h)), 0);
        /* ACMD22 fails as well: an error either way */
        h = (host_t){.spi = spi, .card = {.fails = 100, .first = CRC, .data = true}, .count_fails = TIMEOUT};
        CHECK_EQ(sd_keep_result(&h.keep, idf_write(&h)), TIMEOUT);
    }
    /* A write that worked on a later try has not failed. */
    host_t h = {.spi = true, .card = {.fails = 2, .first = CRC, .data = true}};
    CHECK_EQ(sd_keep_result(&h.keep, idf_write(&h)), 0);
    /* Only writes count: a failed status is the driver's to judge. */
    sd_keep_t k = {0};
    sd_keep_note(&k, 13, 0, TIMEOUT, 0);
    sd_keep_note(&k, 18, 1024, 0, TIMEOUT);
    CHECK_EQ(k.err, 0);
}

/* What a card in SD mode says after a write (CMD13). */
static void status(void)
{
    CHECK(!sd_status_failed(0x00000900));       /* ready, transfer state */
    CHECK(!sd_status_failed(0x00000E00));       /* still programming */
    CHECK(!sd_status_failed(0x80000900));       /* read ahead past the end */
    CHECK(!sd_status_failed(0x00C00920));       /* about the command before; expects an application command */
    for (int bit = 0; bit < 32; bit++) {
        const bool error = bit == 30 || bit == 29 || bit == 26 || (bit >= 19 && bit <= 21);
        CHECK_EQ(sd_status_failed(0x900u | 1u << bit), error);
    }
}

/* A card in SPI mode that tells of a failed write only in its status, which reading clears, and answers that arrive damaged. */
typedef struct {
    int bad_writes, damaged, no_mem;    /* so many writes fail; so many answers are damaged; so many questions get no memory */
    bool error, stored;                 /* in the status; the blocks are on the card */
    int writes, asked;
    int64_t ms;
} told_t;

static int ask(void *ctx)
{
    told_t *c = ctx;
    if (c->no_mem > 0) {
        c->no_mem--;
        return NO_MEM;                  /* not sent */
    }
    c->asked++;
    const bool error = c->error;
    c->error = false;
    return c->damaged > 0 ? (c->damaged--, TIMEOUT) : error ? -1 : 0;
}

static void told_wait(void *ctx) { ((told_t *)ctx)->ms += SD_RETRY_STEP_MS; }
static int64_t told_now(void *ctx) { return ((told_t *)ctx)->ms; }

static int write_and_ask(void *ctx)
{
    static const sd_retry_ops_t q = {.run = ask, .wait = told_wait, .now_ms = told_now};
    told_t *c = ctx;
    c->writes++;
    c->stored = c->bad_writes <= 0;
    c->error = !c->stored;
    c->bad_writes--;
    return sd_retry_status(&q, c, NO_MEM);
}

static void told_stop(void *ctx) { ((told_t *)ctx)->error = false; }

static void answers(void)
{
    static const sd_retry_ops_t w = {write_and_ask, told_stop, told_wait, told_now};
    /* The write failed and the answer that says so is damaged: written again, not asked again. */
    told_t c = {.bad_writes = 1, .damaged = 1};
    CHECK_EQ(sd_retry_write(&w, &c, NO_MEM), 0);
    CHECK(c.stored && c.writes == 2 && c.asked == 2);
    c = (told_t){.bad_writes = 1};
    CHECK_EQ(sd_retry_write(&w, &c, NO_MEM), 0);
    CHECK(c.stored && c.writes == 2);
    c = (told_t){.bad_writes = 100, .damaged = 100};
    CHECK_EQ(sd_retry_write(&w, &c, NO_MEM), TIMEOUT);
    CHECK_EQ(c.writes, SD_RETRY_TRIES);
    /* No memory for the question: it waits, and a damaged answer after that still means writing again. */
    c = (told_t){.bad_writes = 1, .damaged = 1, .no_mem = 2};
    const int err = sd_retry_write(&w, &c, NO_MEM);
    CHECK(SD_RETRY_MS ? err == 0 && c.stored && c.writes == 2 : err == NO_MEM && c.writes == 1);
    c = (told_t){.no_mem = 1000000};
    CHECK_EQ(sd_retry_write(&w, &c, NO_MEM), NO_MEM);
    CHECK(c.writes == 1 && c.ms == SD_RETRY_MS);
}

#if SD_RETRY_MS == 0
/* Before ESP-IDF 6: nothing waits for memory, but the card is still brought out of the transfer, and bus errors are repeated. */
int main(void)
{
    writes();
    kept();
    status();
    answers();
    card_t c = {.fails = 1, .first = NO_MEM};
    CHECK_EQ(go(&c, 18, 1024), NO_MEM);
    CHECK(c.runs == 1 && c.waits == 0 && c.stops == 1 && !c.sending);
    c = (card_t){.fails = 1, .first = NO_MEM};
    CHECK_EQ(go(&c, 13, 0), NO_MEM);
    CHECK(c.runs == 1 && c.stops == 0);
    c = (card_t){.fails = 3, .first = TIMEOUT};
    CHECK_EQ(go(&c, 18, 1024), 0);
    CHECK_EQ(c.runs, 4);
    c = (card_t){.fails = 100, .first = NO_MEM, .data = true};
    CHECK_EQ(sd_retry_write(&ops, &c, NO_MEM), NO_MEM);
    CHECK(c.runs == 1 && c.stops == 1 && !c.sending);
    c = (card_t){.fails = 1, .first = TIMEOUT, .after = 1, .then = NO_MEM, .data = true};     /* memory gives out on a repeat */
    CHECK_EQ(sd_retry_write(&ops, &c, NO_MEM), NO_MEM);
    CHECK(c.runs == 2 && c.stops == 2 && !c.sending);
    return DONE();
}
#else
int main(void)
{
    writes();
    kept();
    status();
    answers();
    card_t c = {0};
    CHECK_EQ(go(&c, 18, 16384), 0);
    CHECK_EQ(c.runs, 1);
    CHECK_EQ(c.stops + c.waits, 0);

    /* A moment's shortage: the card is stopped before the read is repeated. */
    c = (card_t){.fails = 3, .first = NO_MEM};
    CHECK_EQ(go(&c, 18, 16384), 0);
    CHECK_EQ(c.runs, 4);
    CHECK_EQ(c.stops, 3);

    c = (card_t){.fails = 1, .first = NO_MEM};
    CHECK_EQ(go(&c, 17, 512), 0);
    CHECK_EQ(c.runs, 2);

    /* The status command moves no data: nothing to stop. */
    c = (card_t){.fails = 2, .first = NO_MEM};
    CHECK_EQ(go(&c, 13, 0), 0);
    CHECK_EQ(c.runs, 3);
    CHECK_EQ(c.stops, 0);

    /* It does not last for ever. */
    c = (card_t){.fails = 1000000, .first = NO_MEM};
    CHECK_EQ(go(&c, 18, 16384), NO_MEM);
    CHECK_EQ(c.ms, SD_RETRY_MS);
    CHECK_EQ(c.runs, 1 + SD_RETRY_MS / SD_RETRY_STEP_MS);

    /* After a failure for memory, another error is repeated too; the cause given stays memory. */
    c = (card_t){.fails = 1, .first = NO_MEM, .after = 2, .then = TIMEOUT};
    CHECK_EQ(go(&c, 18, 1024), 0);
    CHECK_EQ(c.runs, 4);
    c = (card_t){.fails = 1, .first = NO_MEM, .after = 1000000, .then = TIMEOUT};
    CHECK_EQ(go(&c, 18, 1024), NO_MEM);

    /* Another error in a block read (a bit lost on the bus): the card is stopped, and three more tries. */
    c = (card_t){.fails = 1, .first = TIMEOUT};
    CHECK_EQ(go(&c, 18, 1024), 0);
    CHECK_EQ(c.runs, 2);
    CHECK_EQ(c.stops, 1);
    c = (card_t){.fails = 3, .first = TIMEOUT};
    CHECK_EQ(go(&c, 17, 512), 0);
    c = (card_t){.fails = 100, .first = TIMEOUT};
    CHECK_EQ(go(&c, 17, 512), TIMEOUT);
    CHECK_EQ(c.runs, SD_RETRY_TRIES);
    CHECK(c.stops == SD_RETRY_TRIES && !c.sending);     /* after the last try too */
    /* A card that is gone: each try takes long, and there is no second one. */
    c = (card_t){.fails = 100, .first = TIMEOUT, .takes_ms = SD_RETRY_OTHER_MS};
    CHECK_EQ(go(&c, 18, 1024), TIMEOUT);
    CHECK_EQ(c.runs, 1);
    /* The status command too, or a good write would count as failed. */
    c = (card_t){.fails = 3, .first = TIMEOUT};
    CHECK_EQ(go(&c, 13, 0), 0);
    CHECK(c.runs == 4 && c.stops == 0);
    c = (card_t){.fails = 100, .first = TIMEOUT};
    CHECK_EQ(go(&c, 13, 0), TIMEOUT);
    CHECK_EQ(c.runs, SD_RETRY_TRIES);

    /* A write: the card is always brought out of it, after the last try too. Not repeated for want of memory. */
    c = (card_t){.fails = 2, .first = TIMEOUT, .data = true};
    CHECK_EQ(sd_retry_write(&ops, &c, NO_MEM), 0);
    CHECK(c.runs == 3 && c.stops == 2 && !c.sending);
    c = (card_t){.fails = 100, .first = TIMEOUT, .data = true};
    CHECK_EQ(sd_retry_write(&ops, &c, NO_MEM), TIMEOUT);
    CHECK(c.runs == SD_RETRY_TRIES && c.stops == SD_RETRY_TRIES && !c.sending);
    c = (card_t){.fails = 1, .first = TIMEOUT, .data = true, .takes_ms = SD_RETRY_MS};   /* it waited for memory first */
    CHECK_EQ(sd_retry_write(&ops, &c, NO_MEM), 0);
    CHECK_EQ(c.runs, 2);
    c = (card_t){.fails = 100, .first = NO_MEM, .data = true};
    CHECK_EQ(sd_retry_write(&ops, &c, NO_MEM), NO_MEM);
    CHECK(c.runs == 1 && c.stops == 1 && !c.sending);
    c = (card_t){.data = true};
    CHECK_EQ(sd_retry_write(&ops, &c, NO_MEM), 0);
    CHECK(c.runs == 1 && c.stops == 0);

    /* Other commands are not repeated here. */
    const uint32_t others[][2] = {{24, 512}, {25, 1024}, {12, 0}, {55, 0}, {13, 64}};
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        c = (card_t){.fails = 1, .first = NO_MEM};
        CHECK_EQ(go(&c, others[i][0], others[i][1]), NO_MEM);
        CHECK_EQ(c.runs, 1);
    }
    return DONE();
}
#endif
