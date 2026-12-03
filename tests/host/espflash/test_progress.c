/* Progress, speed, time left, the baud plan and the boot output filter. */
#include <string.h>
#include "baud.h"
#include "monfilter.h"
#include "progress.h"
#include "t.h"

int main(void)
{
    prog_t p;
    prog_init(&p, 1000000, 10000);
    CHECK(prog_percent(&p) == 0 && prog_rate(&p) == 0 && prog_eta_s(&p) == -1);

    /* 92160 bytes per second on the wire: 46080 bytes every 500 ms */
    uint64_t wire = 0;
    for (int i = 1; i <= 10; i++) {
        wire += 46080;
        prog_set(&p, wire, wire, 10000 + (uint32_t)i * 500);
    }
    CHECK(prog_rate(&p) == 92160);
    CHECK(prog_percent(&p) == 46);              /* 460800 of 1000000 */
    int32_t eta = prog_eta_s(&p);
    CHECK(eta >= 5 && eta <= 7);                /* 539200 left at 92160 B/s is 5.9 s */

    /* the percentage never goes back and reaches 100 only when done */
    prog_set(&p, 100, wire, 16000);
    CHECK(prog_percent(&p) == 46);
    prog_set(&p, 999999, wire + 1, 16500);
    CHECK(prog_percent(&p) == 99);
    prog_set(&p, 5000000, wire + 2, 17000);     /* more than the total is clamped */
    CHECK(prog_percent(&p) == 100 && prog_eta_s(&p) == 0);

    /* a job of nothing */
    prog_init(&p, 0, 0);
    CHECK(prog_percent(&p) == 0 && prog_eta_s(&p) == -1);

    /* compressed regions: wire bytes stand for more raw bytes */
    CHECK(prog_scale(0, 500, 1000) == 0);
    CHECK(prog_scale(250, 500, 1000) == 500);
    CHECK(prog_scale(500, 500, 1000) == 1000);
    CHECK(prog_scale(600, 500, 1000) == 1000);  /* never beyond the region */
    CHECK(prog_scale(10, 0, 1000) == 1000);
    CHECK(prog_scale(300000000ull, 400000000ull, 800000000ull) == 600000000ull);   /* 64-bit products */

    /* rate smoothing: a stall pulls it down by a quarter at a time, and a time wrap does no harm */
    prog_init(&p, 100000, 4294967000u);
    prog_set(&p, 0, 0, 4294967000u);
    prog_set(&p, 1000, 1000, 4294967000u + 1000);   /* wraps past 2^32 */
    CHECK(prog_rate(&p) == 1000);
    prog_set(&p, 1000, 1000, 4294967000u + 2000);
    CHECK(prog_rate(&p) == 750);

    char b[32];
    fmt_rate(b, sizeof(b), 92160);
    CHECK(!strcmp(b, "90.0 KB/s"));
    fmt_rate(b, sizeof(b), 500);
    CHECK(!strcmp(b, "500 B/s"));
    fmt_rate(b, sizeof(b), 3 * 1024 * 1024 + 524288);
    CHECK(!strcmp(b, "3.5 MB/s"));
    fmt_size(b, sizeof(b), 300);
    CHECK(!strcmp(b, "300 B"));
    fmt_size(b, sizeof(b), 524288);
    CHECK(!strcmp(b, "512 KB"));
    fmt_size(b, sizeof(b), 2 * 1024 * 1024 + 209715);
    CHECK(!strcmp(b, "2.1 MB"));       /* 2.19999 MB is cut to 2.1, not rounded to 2.2 */
    fmt_eta(b, sizeof(b), 65);
    CHECK(!strcmp(b, "1:05"));
    fmt_eta(b, sizeof(b), -1);
    CHECK(!strcmp(b, "--"));
    fmt_eta(b, sizeof(b), 3725);
    CHECK(!strcmp(b, "1:02:05"));

    /* baud plan */
    uint32_t pl[3];
    CHECK(baud_normalize(921600) == 921600 && baud_normalize(460800) == 460800);
    CHECK(baud_normalize(115200) == 115200 && baud_normalize(9600) == 115200 && baud_normalize(0) == 115200 && baud_normalize(-5) == 115200);
    CHECK(baud_plan(0x10C4, 921600, pl) == 3 && pl[0] == 921600 && pl[1] == 460800 && pl[2] == 115200);
    CHECK(baud_plan(0x1A86, 460800, pl) == 2 && pl[0] == 460800 && pl[1] == 115200);
    CHECK(baud_plan(0x0403, 115200, pl) == 1 && pl[0] == 115200);
    CHECK(baud_plan(0x303A, 921600, pl) == 1 && pl[0] == 115200);   /* a chip's own USB port has no baud rate */

    /* boot output filter */
    monfilter_t f;
    char o[64];
    size_t n;
    monfilter_init(&f);
    const uint8_t a[] = "I (31) boot: \x1b[0;32mok\x1b[0m\r\nline2\tx";
    n = monfilter_feed(&f, a, sizeof(a) - 1, o, sizeof(o));
    CHECK(n == strlen("I (31) boot: ok\nline2\tx") && !memcmp(o, "I (31) boot: ok\nline2\tx", n));
    /* a sequence split across two calls */
    monfilter_init(&f);
    n = monfilter_feed(&f, (const uint8_t *)"a\x1b[3", 4, o, sizeof(o));
    CHECK(n == 1 && o[0] == 'a');
    n = monfilter_feed(&f, (const uint8_t *)"1mb", 3, o, sizeof(o));
    CHECK(n == 1 && o[0] == 'b');
    /* junk at the wrong baud rate shows as question marks, control bytes vanish, output is bounded */
    n = monfilter_feed(&f, (const uint8_t *)"\xff\x00\x01\x7f" "z", 5, o, sizeof(o));
    CHECK(n == 2 && o[0] == '?' && o[1] == 'z');
    n = monfilter_feed(&f, (const uint8_t *)"abcdefgh", 8, o, 3);
    CHECK(n == 3);
    DONE("test_progress");
}
