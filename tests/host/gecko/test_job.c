/* The whole job against a scripted stick on a virtual clock: what is reported when an upload fails at
 * its first block, other bootloaders, stray CAN, late ACKs, and the questions around DTR/RTS. */
#include <stdlib.h>
#include <string.h>
#include "gecko_job.h"
#include "gbl_build.h"
#include "../t.h"

enum { M_GOOD, M_CANCEL_1, M_CANCEL_BEFORE, M_LOST_1, M_SILENT_1, M_NAK, M_LIMIT, M_EM357, M_VERSION_A, M_ONE_CAN,
       M_REFUSE, M_LATE_ACK, M_APP };

static struct { uint32_t at; uint8_t c; } q[30000];
static struct {
    int mode, qh, qt, fl, pulses, runs, uploads, hit;
    uint32_t clock, blocks, got, last_at;
    bool up, in_app;
    uint8_t next, frame[133], data[30000];
} s;
static img_t img;

static void push(uint8_t c, uint32_t delay)
{
    uint32_t at = s.clock + delay;
    if (at < s.last_at) {
        at = s.last_at;         /* the line keeps its order */
    }
    s.last_at = q[s.qt].at = at;
    q[s.qt++].c = c;
}
static void text(const char *t, uint32_t delay) { while (*t) push((uint8_t)*t++, delay); }
static void menu(void)
{
    text(s.mode == M_EM357 ? "\r\nEM357 Serial Btl v5.4.1.0 b962\r\n1. upload ebl\r\n2. run\r\n3. ebl info\r\nBL > "
         : s.mode == M_VERSION_A ? "\r\nGecko Bootloader v1.A.3\r\n1. upload gbl\r\nBL > "
                                 : "\r\nGecko Bootloader v1.12.00\r\n1. upload gbl\r\n2. run\r\nBL > ", 2);
}

static void block(void)
{
    s.blocks++;
    if (s.mode == M_CANCEL_1 || s.mode == M_LOST_1 || s.mode == M_SILENT_1) return;
    if (s.mode == M_NAK || s.mode == M_LIMIT) { push(0x15, 2); return; }
    if (s.mode == M_REFUSE && s.blocks == 3) {
        push(0x18, 1);
        text("\r\nSerial upload aborted\r\nerror 0x42\r\n", 5);
        menu();
        s.up = false;
        return;
    }
    if (s.mode == M_ONE_CAN && s.blocks == 5) { push(0x18, 1); return; }
    if (s.frame[1] == (uint8_t)(s.next - 1)) { push(0x06, 2); return; }     /* a repeat */
    if (s.frame[1] != s.next) {
        text("\r\nSerial upload aborted\r\nerror 0x03\r\n", 2);
        s.up = false;
        return;
    }
    s.next++;
    memcpy(s.data + s.got, s.frame + 3, 128);
    s.got += 128;
    if (s.mode == M_LATE_ACK && s.got == 20 * 128) { push(0x06, 12000); return; }   /* past the reply time */
    if (s.mode == M_LATE_ACK && s.got == 30 * 128 && !s.hit) {                     /* then one bit error */
        s.hit = 1;
        s.next--;
        s.got -= 128;
        push(0x15, 2);
        return;
    }
    push(0x06, 2);
}

static int rd(void *c, uint8_t *b, size_t max, uint32_t ms)
{
    (void)c;
    (void)max;
    if (s.mode == M_LOST_1 && s.blocks) return -1;
    if (s.qh < s.qt && q[s.qh].at <= s.clock + ms) {
        if (q[s.qh].at > s.clock) s.clock = q[s.qh].at;
        *b = q[s.qh++].c;
        return 1;
    }
    s.clock += ms;
    return 0;
}

static int wr(void *c, const uint8_t *d, size_t n)
{
    (void)c;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = d[i];
        if (s.in_app) continue;
        if (!s.up) {
            if (b == '1') {
                s.up = true;
                s.uploads++;
                s.next = 1;
                text("\r\nbegin upload\r\n", 1);
                if (s.mode != M_CANCEL_BEFORE) push('C', 5);
            } else if (b == '2') {
                s.runs++;
                s.in_app = true;
            } else {
                menu();
            }
        } else if (s.fl) {
            s.frame[s.fl++] = b;
            if (s.fl == 133) { s.fl = 0; block(); }
        } else if (b == 0x01) {
            s.frame[s.fl++] = b;
        } else if (b == 0x18) {
            s.up = false;
            text("\r\nSerial upload aborted\r\nerror 0x18\r\n", 2);
            menu();
        } else if (b == 0x04) {
            push(0x06, 1);
            text("\r\nSerial upload complete\r\n", 2);
            menu();
            s.up = false;
        }
    }
    return 0;
}

static uint32_t now(void *c) { (void)c; return s.clock; }
static void nap(void *c, uint32_t ms) { (void)c; s.clock += ms; }
static int lines(void *c, bool dtr, bool rts)
{
    (void)c;
    if (dtr && !rts) s.pulses++;
    if (!dtr && !rts && s.pulses) s.in_app = false;
    return 0;
}
static bool cancelled(void *c)
{
    (void)c;
    return (s.mode == M_CANCEL_1 && s.blocks) || (s.mode == M_CANCEL_BEFORE && s.uploads);
}
static int rf(void *c, uint32_t off, uint8_t *b, size_t len)
{
    (void)c;
    memcpy(b, img.b + off, len);
    return (int)len;
}

static bool say_write, say_reset, say_run;
static int asked_reset;
static bool confirm(void *c, const gecko_facts_t *f) { (void)c; (void)f; return say_write; }
static bool confirm_reset(void *c) { (void)c; asked_reset++; return say_reset; }
static bool offer_run(void *c) { (void)c; return say_run; }

static gecko_report_t r;
static gecko_result_t run(int mode)
{
    memset(&s, 0, sizeof s);
    s.mode = mode == M_APP ? M_GOOD : mode;
    s.in_app = mode == M_APP;
    asked_reset = 0;
    gecko_job_cfg_t cfg = {
        .io = {.read = rd, .write = wr, .now_ms = now, .sleep_ms = nap, .set_lines = lines, .cancelled = cancelled},
        .file = {rf, NULL, img.n},
        .xm = {.total_timeout_ms = mode == M_LIMIT ? 20 : 0},
        .confirm = confirm,
        .confirm_reset = confirm_reset,
        .offer_run = offer_run,
    };
    return gecko_job_run(&cfg, &r);
}

int main(void)
{
    img_start(&img, 0);
    img_prog(&img, 0x4000, 20000);
    img_end(&img);
    say_write = true;

    CHECK(run(M_GOOD) == GECKO_OK && r.stick_changed && !asked_reset && s.runs == 1);
    /* 1: the first block is out and not acknowledged: the stick may have been written */
    CHECK(run(M_CANCEL_1) == GECKO_UPLOAD_CANCELLED && r.stick_changed && !r.acked_bytes);
    CHECK(run(M_LOST_1) == GECKO_UPLOAD_LOST && r.stick_changed && !r.acked_bytes);
    CHECK(run(M_SILENT_1) == GECKO_UPLOAD_TIMEOUT && r.stick_changed && !r.acked_bytes);
    CHECK(run(M_CANCEL_BEFORE) == GECKO_CANCELLED && !r.stick_changed && !s.blocks);
    /* 3: our own end of the transfer, not the bootloader's answer to our CAN */
    CHECK(run(M_NAK) == GECKO_UPLOAD_TIMEOUT && r.xm_err == GECKO_XM_NAK && !r.has_boot_error);
    CHECK(run(M_LIMIT) == GECKO_UPLOAD_TIMEOUT && r.xm_err == GECKO_XM_TIME_LIMIT);
    CHECK(run(M_REFUSE) == GECKO_UPLOAD_REJECTED && r.has_boot_error && r.boot_error == 0x42);
    /* 2, 8 */
    CHECK(run(M_EM357) == GECKO_OTHER_BOOTLOADER && !s.uploads && !asked_reset);
    CHECK(run(M_VERSION_A) == GECKO_OK && !strcmp(r.facts.bootloader_version, "1.A.3"));
    /* 6, 4 */
    CHECK(run(M_ONE_CAN) == GECKO_OK && r.retries == 1);
    CHECK(run(M_LATE_ACK) == GECKO_OK && r.retries == 2 && !memcmp(s.data, img.b, img.n));
    /* 7: DTR/RTS only after a yes; a later no can start the application again */
    say_reset = false;
    CHECK(run(M_APP) == GECKO_NOT_CONFIRMED && asked_reset == 1 && !s.pulses && !r.note[0]);
    say_reset = true;
    say_write = false;
    say_run = true;
    CHECK(run(M_APP) == GECKO_NOT_CONFIRMED && s.pulses == 1 && s.runs == 1 && strstr(r.note, "start"));
    say_run = false;
    CHECK(run(M_APP) == GECKO_NOT_CONFIRMED && !s.runs && strstr(r.note, "still in its bootloader"));
    return DONE();
}
