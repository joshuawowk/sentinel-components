/* The whole job over a pseudo-terminal, against sim_gecko.py (run_e2e.py starts both).
 *   test_e2e <pty> <image> <mode> <expected result code> */
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "gecko_job.h"
#include "../t.h"

static int fd;
static FILE *img;
static const char *mode;
static uint32_t acked;
static gecko_facts_t seen;
static int states;

static int rd(void *c, uint8_t *buf, size_t max, uint32_t ms)
{
    (void)c;
    struct pollfd p = {fd, POLLIN, 0};
    int k = poll(&p, 1, (int)ms);
    if (k <= 0) return k;
    ssize_t n = read(fd, buf, max);
    return n > 0 ? (int)n : -1;
}
static int wr(void *c, const uint8_t *d, size_t n)
{
    (void)c;
    while (n) {
        ssize_t k = write(fd, d, n);
        if (k <= 0) return -1;
        d += k;
        n -= (size_t)k;
    }
    return 0;
}
static uint32_t now(void *c)
{
    (void)c;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static void nap(void *c, uint32_t ms) { (void)c; usleep(ms * 1000); }
static int lines(void *c, bool dtr, bool rts)
{
    char mark[4] = {0x1b, 'L', dtr ? '1' : '0', rts ? '1' : '0'};
    return wr(c, (const uint8_t *)mark, 4);
}
static bool cancelled(void *c) { (void)c; return !strcmp(mode, "cancel") && acked > 2000; }
static void progress(void *c, uint32_t sent, uint32_t total) { (void)c; (void)total; acked = sent; }
static int read_at(void *c, uint32_t off, uint8_t *buf, size_t len)
{
    (void)c;
    if (fseek(img, (long)off, SEEK_SET)) return -1;
    size_t n = fread(buf, 1, len, img);
    /* "changed": the card gives other bytes once the upload has begun */
    if (!strcmp(mode, "changed") && acked && off > 1000 && n) buf[0] ^= 1;
    return (int)n;
}
static bool confirm(void *c, const gecko_facts_t *f)
{
    (void)c;
    seen = *f;
    return strcmp(mode, "decline") != 0;
}
static bool agree(void *c) { (void)c; return true; }
static void state(void *c, gecko_state_t s) { (void)c; (void)s; states++; }

int main(int argc, char **argv)
{
    if (argc != 5) return 2;
    mode = argv[3];
    fd = open(argv[1], O_RDWR | O_NOCTTY);
    img = fopen(argv[2], "rb");
    if (fd < 0 || !img) return 2;
    struct termios t;
    tcgetattr(fd, &t);
    cfmakeraw(&t);
    tcsetattr(fd, TCSANOW, &t);
    fseek(img, 0, SEEK_END);

    gecko_job_cfg_t cfg = {
        .io = {.read = rd, .write = wr, .now_ms = now, .sleep_ms = nap, .set_lines = lines, .cancelled = cancelled},
        .file = {read_at, NULL, (uint32_t)ftell(img)},
        .installed = {.fw_type = "zigbee_ncp", .fw_version = "8.0.0", .has_address = true, .flash_address = 0x08006000},
        .xm = {.start_timeout_ms = 5000, .reply_timeout_ms = 500, .progress = progress},
        .confirm = confirm,
        .confirm_reset = agree,
        .state = state,
    };
    static gecko_report_t r;
    int want = atoi(argv[4]);
    gecko_result_t got = gecko_job_run(&cfg, &r);
    printf("result %d (%s) state %d xm %d sent %u retries %u boot 0x%X '%s'\n", got, gecko_result_text(got),
           r.stopped_in, r.xm_err, (unsigned)r.acked_bytes, (unsigned)r.retries, (unsigned)r.boot_error, r.boot_text);
    CHECK((int)got == want);
    CHECK(states > 0);
    if (got == GECKO_OK) {
        CHECK(r.stick_changed && r.acked_bytes == cfg.file.size && r.stopped_in == GECKO_ST_DONE);
        CHECK(!strcmp(seen.bootloader_version, "1.12.00"));
        CHECK(seen.flags == (GECKO_FACT_DOWNGRADE | GECKO_FACT_CHIP_FAMILY));
    }
    if (got == GECKO_UPLOAD_REJECTED) CHECK(r.has_boot_error);
    if (got <= GECKO_UPLOAD_NOT_STARTED && got != GECKO_OK) CHECK(!r.stick_changed && !r.acked_bytes);
    if (got > GECKO_UPLOAD_NOT_STARTED) CHECK(r.stick_changed);
    fclose(img);
    close(fd);
    return DONE();
}
