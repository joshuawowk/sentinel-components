/*
 * sapp_core's console (console.c, included to reach its console task) over a fake USB-Serial-JTAG
 * driver: replies while the driver's "connected" flag is down (issue 133), a host that stops
 * reading or goes away in the middle of a transfer, log lines, and the "@ok" line of a command
 * that sent bytes. Time is s_now, in ticks of 1 ms; only the fakes move it.
 */
#include <setjmp.h>
#include <stdarg.h>
#include <string.h>
#include "t.h"
#include "../../sapp_core/console.c"

/* ---------------------------------------------------------------- the fakes */

static TickType_t s_now;
static TickType_t s_down_from, s_down_to;       /* "not connected" in [from, to) */
static TickType_t s_stop_from, s_stop_to;       /* the host reads nothing in [from, to) */
static TickType_t s_stop_every, s_stop_for;     /* and nothing in the first `for` ticks of every `every` */
static TickType_t s_per_line;                   /* time one write takes the sender */
static bool s_otg;
static char s_got[400000];                      /* what the host received */
static size_t s_ngot;
static size_t s_ring;                           /* bytes in the 4 KB transmit buffer */

void vTaskDelay(TickType_t t) { s_now += t; }
TickType_t xTaskGetTickCount(void) { return s_now; }
bool sapp_usb_c_is_otg(void) { return s_otg; }
bool usb_serial_jtag_is_connected(void) { return s_now < s_down_from || s_now >= s_down_to; }

/* As ESP-IDF's: all of it or nothing, waiting for room; the flag is not looked at. */
int usb_serial_jtag_write_bytes(const void *src, size_t size, uint32_t ticks)
{
    const TickType_t end = s_now + ticks;
    s_now += s_per_line;
    for (;;) {
        bool reads = (s_now < s_stop_from || s_now >= s_stop_to) && (!s_stop_every || s_now % s_stop_every >= s_stop_for);
        if (reads) {
            s_ring = 0;
        }
        if (s_ring + size <= 4096) {
            s_ring += size;
            memcpy(s_got + s_ngot, src, size);
            s_ngot += size;
            s_got[s_ngot] = 0;
            return (int)size;
        }
        if (s_now >= end) {
            return 0;
        }
        s_now++;
    }
}

esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *cfg) { (void)cfg; return ESP_OK; }
int usb_serial_jtag_read_bytes(void *b, uint32_t n, uint32_t t) { (void)b; (void)n; (void)t; return 0; }
BaseType_t xTaskCreate(void (*fn)(void *), const char *n, uint32_t s, void *a, UBaseType_t p, void *h)
{
    (void)fn; (void)n; (void)s; (void)a; (void)p; (void)h;
    return pdPASS;
}

static void *s_item;
static jmp_buf s_idle;
QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item) { (void)len; (void)item; return NULL; }
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t w)
{
    (void)q; (void)w;
    s_item = *(void *const *)item;
    return pdTRUE;
}
/* An empty queue ends the console task's loop: back to run(). */
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t w)
{
    (void)q; (void)w;
    if (!s_item) {
        longjmp(s_idle, 1);
    }
    *(void **)item = s_item;
    s_item = NULL;
    return pdTRUE;
}

/* ---------------------------------------------------------------- the tests */

static const TickType_t FOREVER = 0x7fffffff;

static void fresh(void)
{
    s_now = 1000;
    s_down_from = s_down_to = s_stop_from = s_stop_to = 0;
    s_stop_every = s_stop_for = s_per_line = 0;
    s_otg = false;
    s_ngot = s_ring = 0;
    s_got[0] = 0;
    memset(&s_usj_stats, 0, sizeof(s_usj_stats));
    s_usj_stalled = false;
}

/* A command line from the host, run by the console task; the time it took. */
static TickType_t run_on(console_tp_t *tp, const char *line)
{
    const TickType_t t0 = s_now;
    console_tp_input(tp, line, strlen(line));
    console_tp_input(tp, "\n", 1);
    if (!setjmp(s_idle)) {
        console_task(NULL);
    }
    return s_now - t0;
}

static TickType_t run(const char *line) { return run_on(&s_usj, line); }

static int count(const char *what)
{
    int n = 0;
    for (const char *p = s_got; (p = strstr(p, what)); p += strlen(what)) {
        n++;
    }
    return n;
}

#define BLOB_LINES 118                  /* the 106,025 B transfer of issue 133 */
static uint8_t s_data[106025];

static void cmd_pull(int argc, char **argv)
{
    (void)argc; (void)argv;
    console_send_blob(s_data, sizeof(s_data));
    console_ok("bytes=%u", (unsigned)sizeof(s_data));       /* as an app that says it itself */
}

static void cmd_pieces(int argc, char **argv)
{
    (void)argc; (void)argv;
    console_send_blob((const uint8_t *)"1234", 4);
    console_send_blob((const uint8_t *)"56789", 5);
    console_ok("shot");
}

static void cmd_empty(int argc, char **argv)
{
    (void)argc; (void)argv;
    console_send_blob(NULL, 0);
    console_ok("nothing");
}

static void cmd_long(int argc, char **argv)
{
    (void)argv;
    char text[600];
    memset(text, 'x', sizeof(text) - 1);
    text[sizeof(text) - 1] = 0;
    if (argc > 1) {
        console_send_blob((const uint8_t *)"123456789", 9);
    }
    console_ok("%s", text);
}

static void cmd_plain(int argc, char **argv)
{
    (void)argc; (void)argv;
    console_line("a line");
    console_ok("plain");
}

static void cmd_fail(int argc, char **argv)
{
    (void)argc; (void)argv;
    console_send_blob((const uint8_t *)"123456789", 9);
    console_err("the card is gone");
}

static void test_flag_down_for_a_moment(void)
{
    /* The flag drops for 5 ms, 20 lines into the transfer (1.7 ms a line on a Tab5). */
    fresh();
    s_per_line = 2;
    s_down_from = s_now + 40;
    s_down_to = s_down_from + 5;
    run("pull");
    CHECK(count("@data ") == BLOB_LINES);
    CHECK(count("\n@ok bytes=106025 crc=") == 1);
    CHECK(s_usj_stats.held == 1 && s_usj_stats.held_max_ms >= 1 && s_usj_stats.held_max_ms <= 5);
    CHECK(s_usj_stats.dropped_gone == 0 && s_usj_stats.dropped_full == 0);

    /* It is down when the "@ok" is due: a host without it waited a minute. */
    fresh();
    s_down_from = s_now;
    s_down_to = s_now + 30;
    CHECK(run("plain") <= 30);
    CHECK(count("\n@ a line\n") == 1 && count("\n@ok plain\n") == 1);
}

static void test_host_pauses(void)
{
    /* The host stops reading for a moment, or for most of the second a command waits: nothing is
     * lost, and the command takes no longer than the pause. */
    static const TickType_t pauses[] = {150, 500, 900};
    for (size_t i = 0; i < sizeof(pauses) / sizeof(pauses[0]); i++) {
        fresh();
        s_stop_from = s_now;
        s_stop_to = s_now + pauses[i];
        CHECK(run("pull") <= pauses[i] + 5);
        CHECK(count("@data ") == BLOB_LINES);
        CHECK(count("\n@ok bytes=106025 crc=") == 1);
        CHECK(s_usj_stats.dropped_full == 0);
    }

    /* Again and again, 600 ms each time, and it takes a few lines in between: whole all the same. */
    fresh();
    s_per_line = 2;
    s_stop_every = 650;
    s_stop_for = 600;
    run("pull");
    CHECK(count("@data ") == BLOB_LINES);
    CHECK(count("\n@ok bytes=106025 crc=") == 1);

    /* For 1.2 s: longer than a command waits. Lines are lost, the counter has them all. */
    fresh();
    s_per_line = 2;
    s_stop_from = s_now;
    s_stop_to = s_now + 1200;
    CHECK(run("pull") <= 1000 + 2 * (BLOB_LINES + 1) + 5);
    CHECK(s_usj_stats.dropped_full >= 1);
    CHECK(count("@data ") + count("\n@ok ") == BLOB_LINES + 1 - (int)s_usj_stats.dropped_full);
}

static void test_host_gone(void)
{
    /* The cable goes 20 lines into the transfer: the whole command waits a second, not a line's
     * wait 98 times over, and leaves nothing behind for the next host. */
    fresh();
    s_per_line = 2;
    s_down_from = s_now + 40;
    s_down_to = FOREVER;
    CHECK(run("pull") <= 40 + 1000 + 5);
    CHECK(s_usj_stats.dropped_gone >= 90);
    CHECK(count("@ok") == 0);

    /* A short reply to a host that looks gone waits 200 ms a line, not the second. */
    fresh();
    s_down_from = s_now;
    s_down_to = FOREVER;
    CHECK(run("fail") <= 2 * 200 + 5);
    CHECK(s_usj_stats.dropped_gone == 2 && s_ngot == 0);

    /* Still "connected", and nobody reads the port. */
    fresh();
    s_stop_from = s_now;
    s_stop_to = FOREVER;
    CHECK(run("pull") <= 1000 + 5);
    CHECK(s_usj_stats.dropped_full >= 90);

    /* The next command has its own second. */
    s_stop_to = s_now + 100;
    CHECK(run("plain") <= 110);
    CHECK(count("\n@ok plain\n") == 1);

    /* USB-C is the OTG controller's: nothing to wait for. */
    fresh();
    s_otg = true;
    s_down_from = 0;
    s_down_to = FOREVER;
    CHECK(run("pull") == 0);
}

static void test_no_waiting_outside_replies(void)
{
    fresh();
    s_down_from = 0;
    s_down_to = FOREVER;
    const TickType_t t0 = s_now;
    for (int i = 0; i < 100; i++) {
        CHECK(console_usj_log("I (1) x: y\n", 11));
    }
    CHECK(s_now == t0);
    CHECK(s_usj_stats.dropped_log == 100);
    console_line("nobody asked");       /* outside a command */
    CHECK(s_now == t0);
    CHECK(s_ngot == 0);
    CHECK(s_usj_stats.dropped_gone == 0);

    /* Connected and not reading: one wait of 20 ms, then none, as before. */
    fresh();
    s_stop_from = 0;
    s_stop_to = FOREVER;
    s_ring = 4096;
    for (int i = 0; i < 100; i++) {
        console_usj_log("I (1) x: y\n", 11);
    }
    CHECK(s_now - 1000 <= 20);
}

static void test_end_line(void)
{
    /* The CRC-32 of "123456789" is cbf43926, however many pieces it came in. */
    fresh();
    run("pieces");
    CHECK(count("\n@ok shot bytes=9 crc=cbf43926\n") == 1);
    run("empty");
    CHECK(count("\n@ok nothing bytes=0 crc=00000000\n") == 1);

    /* Nothing is carried over to the next command, or after a failed one. */
    fresh();
    run("fail");
    CHECK(count("\n@err the card is gone\n") == 1);
    run("plain");
    CHECK(count("\n@ok plain\n") == 1);
    console_ok("outside");
    CHECK(count("\n@ok outside\n") == 1);

    /* A long text is cut, the length and the CRC are not. */
    fresh();
    run("long blob");
    CHECK(count("x bytes=9 crc=cbf43926\n") == 1);
    CHECK(s_ngot < 400 + 20);
    fresh();
    run("long");
    CHECK(s_ngot == 398 && s_got[397] == '\n' && s_got[396] == 'x');
}

static void tcp_write(console_tp_t *tp, const char *s, size_t n)
{
    (void)tp;
    memcpy(s_got + s_ngot, s, n);
    s_ngot += n;
    s_got[s_ngot] = 0;
}

static void test_other_transport(void)
{
    static console_tp_t tcp = {.name = "tcp", .write = tcp_write, .authed = true};
    fresh();
    s_down_from = 0;
    s_down_to = FOREVER;
    console_tp_add(&tcp);
    CHECK(run_on(&tcp, "pull") == 0);
    CHECK(count("@data ") == BLOB_LINES);
    CHECK(count("\n@ok bytes=106025 crc=") == 1);
    console_tp_remove(&tcp);
}

/* The network console and an app that refuses to be left from afar (sapp_remote_set_refuse()). */
static int s_ended;
static bool s_refuses;
static int s_claims;                        /* leaving claimed, less given back */
static void cmd_end(int argc, char **argv) { (void)argc; (void)argv; s_ended++; console_ok("bye"); }
static bool gate(char *text, size_t cap, bool leaving)
{
    s_claims += leaving ? !s_refuses : -1;
    snprintf(text, cap, "Armed: 100%% no.");
    return leaving && s_refuses;
}

static void test_remote_gate(void)
{
    static console_tp_t net = {.name = "net", .write = tcp_write, .authed = true, .peer_known = true};
    static const char *const ends[] = {"launcher", "restart", "handoff files", "handoff files x", "crash panic"};
    static const char *const names[] = {"launcher", "restart", "handoff", "crash"};
    for (int i = 0; i < 4; i++) {
        console_register(names[i], "", cmd_end);
    }
    console_tp_add(&net);
    for (int g = 0; g < 3; g++) {           /* no gate, one that lets go, one that refuses */
        console_set_remote_gate(g ? gate : NULL);
        s_refuses = g == 2;
        for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
            fresh();
            s_ended = 0;
            CHECK(run_on(&net, ends[i]) == 0);
            CHECK(s_claims == 0);           /* given back after a command that returned */
            CHECK(s_ended == (g < 2) && count("\n@err Armed: 100% no.\n") == (g == 2));
            fresh();
            run(ends[i]);                   /* USB: the cable is in the hand of who asks */
            CHECK(s_ended == (g < 2) + 1);
        }
        fresh();
        s_ended = 0;
        CHECK(run_on(&net, "handoff") == 0 && s_ended == 1);        /* only prints */
        CHECK(run_on(&net, "plain") == 0 && count("\n@ok plain\n") == 1);
    }
    net.authed = false;
    fresh();
    CHECK(run_on(&net, "launcher") == 0 && count("Armed") == 0 && count("\n@err auth required\n") == 1);
    console_tp_remove(&net);
    console_set_remote_gate(NULL);
}

int main(void)
{
    for (size_t i = 0; i < sizeof(s_data); i++) {
        s_data[i] = (uint8_t)(i * 7 + (i >> 8));
    }
    console_start();
    console_register("pull", "", cmd_pull);
    console_register("pieces", "", cmd_pieces);
    console_register("empty", "", cmd_empty);
    console_register("long", "", cmd_long);
    console_register("plain", "", cmd_plain);
    console_register("fail", "", cmd_fail);
    test_flag_down_for_a_moment();
    test_host_pauses();
    test_host_gone();
    test_no_waiting_outside_replies();
    test_end_line();
    test_other_transport();
    test_remote_gate();
    return DONE();
}
