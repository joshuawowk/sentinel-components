#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwip/tcp.h"
#include "lwip/api.h"
#include "lwip/priv/sockets_priv.h"
#include "freertos/semphr.h"
#include "sapp_console.h"
#include "nvs.h"
#include "sapp_net.h"
#include "esp_wifi.h"
#include "board.h"
#include "sapp_settings.h"
#include "net_c5_rule.h"
#include "net_priv.h"

/* wifi radio [auto|c6|<key>] ["SSID"]: the radio pick for a network (sapp_net.h, "Two Wi-Fi
 * radios"); without a pick, show it. SSID: default the network in use or saved. */
static void cmd_wifi_radio(int argc, char **argv)
{
    static const char *const picks[] = {"auto", "c6", NULL};
    const char *ssid = argc > 3 ? argv[3] : NULL;
    if (argc > 2) {
        const char *w = argv[2];
        net_pick_t p;
        if (!strcmp(w, "auto")) {
            p = NET_PICK_AUTO;
        } else if (!strcmp(w, "c6")) {
            p = NET_PICK_C6;
        } else if (!strcmp(w, net_wifi_radio_key(NET_RADIO_EXTRA)) && strcmp(w, "-")) {
            p = NET_PICK_EXTRA;
        } else {
            console_err("wifi radio [auto | c6 | %s] [\"SSID\"]", net_wifi_radio_key(NET_RADIO_EXTRA));
            return;
        }
        esp_err_t e = net_wifi_set_pick(ssid, p);
        if (e != ESP_OK) {
            console_err("wifi radio: %s", e == ESP_ERR_INVALID_STATE ? "no second Wi-Fi radio" :
                        e == ESP_ERR_NOT_FOUND ? "no saved network" :
                        e == ESP_ERR_NVS_INVALID_STATE ? "the app's settings are unavailable" : esp_err_to_name(e));
            return;
        }
    }
    net_pick_t p = net_wifi_pick(ssid);
    console_ok("wifi radio %s ssid \"%s\" carried by %s", p == NET_PICK_EXTRA ? net_wifi_radio_key(NET_RADIO_EXTRA) :
               picks[p], ssid ? ssid : net_ssid(), net_wifi_radio_key(net_wifi_radio()));
}

/* wifi [scan | saved | connect <ssid> [pass] | forget | ant [int|ext] | radio ...] */
static void cmd_wifi(int argc, char **argv)
{
    static const char *const names[] = {"off", "idle", "connecting", "connected", "failed"};
    if (argc >= 2 && !strcmp(argv[1], "radio")) {
        cmd_wifi_radio(argc, argv);
        return;
    }
    if (argc >= 3 && !strcmp(argv[1], "c6")) {
        /* wifi c6 off|on: test hook, the radio choice treats the C6 as failed (sapp_net.h) */
        if (!net_test_c6_block(!strcmp(argv[2], "off"))) {
            console_err("wifi c6: no second Wi-Fi radio");
            return;
        }
        console_ok("wifi c6 %s", !strcmp(argv[2], "off") ? "off" : "on");
        return;
    }
    if (argc >= 2 && !strcmp(argv[1], "scan")) {
        static net_ap_t aps[24];
        int n = net_scan(aps, 24);
        for (int i = 0; i < n; i++) {
            console_line("ap %4d ch %2d %s%s radios %s%s%s \"%s\"", aps[i].rssi, aps[i].channel,
                         aps[i].secure ? "secure" : "open", aps[i].known ? " known" : "",
                         aps[i].radios & NET_AP_C6 ? "c6" : "", aps[i].radios == (NET_AP_C6 | NET_AP_EXTRA) ? "+" : "",
                         aps[i].radios & NET_AP_EXTRA ? net_wifi_radio_key(NET_RADIO_EXTRA) : "", aps[i].ssid);
        }
        console_ok("%d networks", n);
        return;
    }
    if (argc >= 2 && !strcmp(argv[1], "ant")) {
        /* wifi ant [int|ext]: which antenna the C6 uses (the Tab5's RF switch, IO expander
         * E1 P0). Changing it here also saves it as setting wifi_ant. */
        if (argc >= 3 && (!strcmp(argv[2], "int") || !strcmp(argv[2], "ext"))) {
            bool ext = !strcmp(argv[2], "ext");
            esp_err_t e = board_set_ext_antenna(ext);
            if (e != ESP_OK) {
                console_err("antenna switch: %s", esp_err_to_name(e));
                return;
            }
            cfg_set_str("wifi_ant", ext ? "ext" : "int");
        }
        char ant[4];
        if (!cfg_get_str("wifi_ant", ant, sizeof(ant)) || !ant[0]) {
            strcpy(ant, "int");
        }
        console_ok("wifi ant %s rssi %d", ant, net_rssi());
        return;
    }
    if (argc >= 2 && !strcmp(argv[1], "saved")) {
        char (*names)[33] = calloc(8, sizeof(*names));
        int n = names ? net_saved(names, 8) : 0;
        for (int i = 0; i < n; i++) {
            console_line("saved %d \"%s\"", i + 1, names[i]);
        }
        free(names);
        console_ok("%d saved", n);
        return;
    }
    if (argc >= 3 && !strcmp(argv[1], "connect")) {
        esp_err_t e = net_connect(argv[2], argc > 3 ? argv[3] : "", 20000);
        if (e != ESP_OK) {
            console_err("connect: %s", esp_err_to_name(e));
            return;
        }
    } else if (argc >= 2 && !strcmp(argv[1], "forget")) {
        net_forget();
    }
    wifi_ap_record_t ap;
    if (net_c6_connected() && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        wifi_phy_mode_t pm = 0;
        esp_wifi_sta_get_negotiated_phymode(&pm);
        console_line("ap %02x:%02x:%02x:%02x:%02x:%02x channel %d second %d rssi %d phy b%d g%d n%d ax%d lr%d negotiated %d",
                     ap.bssid[0], ap.bssid[1], ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5], ap.primary,
                     ap.second, ap.rssi, ap.phy_11b, ap.phy_11g, ap.phy_11n, ap.phy_11ax, ap.phy_lr, (int)pm);
    }
    net_wifi_link_t l;
    if (net_wifi_link(&l)) {
        /* The radio that carries it: band, channel, PHY and rates (sapp_net.h, net_wifi_link_t). */
        console_line("link radio %s \"%s\" band %s channel %u width %u MHz phy %s rssi %d phy_rate %lu.%lu Mbit/s",
                     net_wifi_radio_key(l.radio), l.name, net_wifi_band(l.channel), l.channel, l.bandwidth,
                     net_wifi_phy_name(l.wifi_gen), l.rssi, (unsigned long)(l.phy_kbps / 1000),
                     (unsigned long)(l.phy_kbps % 1000 / 100));
    }
    for (int i = 0; i < net_extra_count(); i++) {
        net_extra_info_t x;
        if (l.radio == NET_RADIO_EXTRA && net_extra_info(i, &x) && x.up && x.status[0]) {
            console_line("link %s", x.status);      /* names the link to the Tab5 and its rate */
        }
    }
    char ip[16], c6[24];
    net_ip(ip);
    net_c6_version(c6, sizeof(c6));
    wifi_ps_type_t ps = WIFI_PS_NONE;
    const char *psn = esp_wifi_get_ps(&ps) != ESP_OK ? "?" : ps == WIFI_PS_NONE ? "none" : ps == WIFI_PS_MIN_MODEM ? "min" : "max";
    char wip[16];
    net_wifi_ip(wip);
    const char *c5text;
    const char *c5 = net_c5_console_word(net_c5_state(), net_c5_look(), &c5text);
    console_line("c5 %s: %s", c5, c5text);
    char note[112];
    net_wifi_addr_note(note, sizeof(note));
    if (note[0]) {
        console_line("address: %s", note);
    }
    char clock[144];
    net_time_note(clock, sizeof(clock));
    if (clock[0]) {
        console_line("time: %s", clock);
    }
    console_ok("wifi %s ssid \"%s\" ip %s rssi %d radio %s wifi_ip %s c6 %s host %s ps %s tcp_kicks %lu",
               names[net_state()], net_ssid(), ip[0] ? ip : "-", net_rssi(), net_wifi_radio_key(net_wifi_radio()),
               wip[0] ? wip : "-", c6[0] ? c6 : "-", net_hostname(), psn, (unsigned long)net_tcp_kicks());
}

/* netif: which interface carries the app's traffic, and each extra interface (sapp_net.h). */
static void cmd_netif(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static const char *const names[] = {"none", "wifi", "eth", "extra"};
    for (int i = 0; i < net_extra_count(); i++) {
        net_extra_info_t x;
        if (net_extra_info(i, &x)) {
            console_line("extra %d \"%s\" %s ip %s prio %d%s%s", i, x.name, x.up ? "up" : "down", x.ip[0] ? x.ip : "-",
                         x.route_prio, x.status[0] ? " " : "", x.status);
        }
    }
    char ip[16];
    net_ip(ip);
    net_if_t a = net_active();
    int ex = net_active_extra();
    net_extra_info_t x;
    console_ok("netif active %s%s%s ip %s mode %s", names[a], ex >= 0 ? " " : "",
               ex >= 0 && net_extra_info(ex, &x) ? x.name : "", ip[0] ? ip : "-", net_mode());
}

/* Cap one connection's send buffer below TCP_SND_BUF (a test aid; lwIP has no SO_SNDBUF).
 * pcb->snd_buf counts free space and ACKs only return what was used, so lowering it on a
 * fresh connection caps the data it can have queued and in flight for good. Runs in the
 * tcpip thread, which owns the pcb. */
typedef struct {
    int fd, want, result;
    SemaphoreHandle_t done;
} sndcap_t;

static void sndcap_cb(void *arg)
{
    sndcap_t *c = arg;
    struct lwip_sock *s = lwip_socket_dbg_get_socket(c->fd);
    c->result = -1;
    if (s && s->conn && s->conn->pcb.tcp) {
        struct tcp_pcb *p = s->conn->pcb.tcp;
        if (p->snd_buf == TCP_SND_BUF && c->want > 0 && c->want < TCP_SND_BUF) {
            p->snd_buf = (tcpwnd_size_t)c->want;
        }
        c->result = (int)p->snd_buf;
    }
    xSemaphoreGive(c->done);
}

static int cap_sndbuf(int fd, int want)
{
    sndcap_t c = {.fd = fd, .want = want, .result = -1, .done = xSemaphoreCreateBinary()};
    if (c.done && tcpip_callback(sndcap_cb, &c) == ERR_OK) {
        xSemaphoreTake(c.done, portMAX_DELAY);
    }
    if (c.done) {
        vSemaphoreDelete(c.done);
    }
    return c.result;
}

/*
 * tcpblast HOST PORT [SECONDS] [CHUNK] [psram|internal] [SNDBUF]
 * Send as fast as possible to HOST:PORT (e.g. `nc -l PORT >/dev/null` on a PC) and report
 * the rate: a measure of what the Wi-Fi link through the C6 can carry for video. SNDBUF
 * (bytes, below the build's TCP_SND_BUF) caps the connection's send buffer, to try smaller
 * buffers without a rebuild.
 */
static void cmd_tcpblast(int argc, char **argv)
{
    if (argc < 3) {
        console_err("usage: tcpblast HOST PORT [SECONDS] [CHUNK] [psram|internal] [SNDBUF]");
        return;
    }
    int secs = argc > 3 ? atoi(argv[3]) : 5, chunk = argc > 4 ? atoi(argv[4]) : 16384;
    bool internal = argc > 5 && !strcmp(argv[5], "internal");
    int sndbuf = argc > 6 ? atoi(argv[6]) : 0;
    if (chunk < 512 || chunk > 65536 || secs < 1 || secs > 60 || sndbuf < 0) {
        console_err("bad arguments");
        return;
    }
    uint8_t *buf = heap_caps_malloc((size_t)chunk, internal ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(argv[2]))};
    inet_pton(AF_INET, argv[1], &a.sin_addr);
    if (!buf || fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        console_err("connect failed");
        if (fd >= 0) {
            close(fd);
        }
        heap_caps_free(buf);
        return;
    }
    memset(buf, 0x5A, (size_t)chunk);
    int snd = cap_sndbuf(fd, sndbuf);
    int64_t t0 = esp_timer_get_time(), end = t0 + (int64_t)secs * 1000000;
    uint64_t total = 0;
    while (esp_timer_get_time() < end) {
        int n = send(fd, buf, (size_t)chunk, 0);
        if (n <= 0) {
            break;
        }
        total += (uint64_t)n;
    }
    int64_t us = esp_timer_get_time() - t0;
    close(fd);
    heap_caps_free(buf);
    console_ok("tcpblast %llu bytes in %lld ms = %.2f Mbit/s (chunk %d, %s, sndbuf %d)", (unsigned long long)total,
               (long long)(us / 1000), us ? (double)total * 8 / (double)us : 0.0, chunk, internal ? "internal" : "psram",
               snd);
}

/*
 * udpblast HOST PORT [SECONDS] [KBPS] [SIZE]
 * Send SIZE-byte datagrams (default 1400) to HOST:PORT at KBPS kbit/s (0 = as fast as the
 * stack takes them) and report what was offered. Each datagram starts with a 32-bit
 * sequence number and the 64-bit send time in microseconds (both big-endian), so a receiver
 * (tools/udp_sink.py) can count loss, loss bursts and reordering. Unlike TCP, nothing is
 * resent and nothing waits for the receiver: it measures what the radio link carries at a
 * given rate. Sends the stack refuses (no room on the way to the C6) are counted by errno
 * and get no sequence number, so the receiver's loss is loss after the datagram left lwIP.
 */
static void cmd_udpblast(int argc, char **argv)
{
    if (argc < 3) {
        console_err("usage: udpblast HOST PORT [SECONDS] [KBPS] [SIZE]");
        return;
    }
    int secs = argc > 3 ? atoi(argv[3]) : 5, kbps = argc > 4 ? atoi(argv[4]) : 10000;
    int size = argc > 5 ? atoi(argv[5]) : 1400;
    if (secs < 1 || secs > 60 || kbps < 0 || kbps > 200000 || size < 12 || size > 1472) {
        console_err("bad arguments");
        return;
    }
    uint8_t *buf = heap_caps_calloc(1, (size_t)size, MALLOC_CAP_INTERNAL);
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(argv[2]))};
    if (!buf || fd < 0 || inet_pton(AF_INET, argv[1], &a.sin_addr) != 1) {
        console_err("bad host or no memory");
        if (fd >= 0) {
            close(fd);
        }
        heap_caps_free(buf);
        return;
    }
    /* errno counts: ENOMEM (lwIP/driver queue full), EAGAIN, anything else */
    uint32_t sent = 0, e_nomem = 0, e_again = 0, e_other = 0;
    int last_errno = 0;
    int64_t t0 = esp_timer_get_time(), end = t0 + (int64_t)secs * 1000000;
    /* microseconds per datagram at the wanted rate, in 1/1024 us so low rates stay exact */
    int64_t step = kbps ? ((int64_t)size * 8 * 1000 * 1024) / kbps : 0;
    int64_t now;
    while ((now = esp_timer_get_time()) < end) {
        if (step) {
            int64_t due = t0 + (((int64_t)(sent + e_nomem + e_again + e_other) * step) >> 10);
            if (due > now + 1000) {
                vTaskDelay(1);      /* ahead of schedule by a tick or more */
                continue;
            }
            if (due > now) {
                continue;           /* the last fraction of a tick: spin */
            }
        }
        /* Only datagrams the stack took get a sequence number: one it refused (counted below)
         * never left the Tab5 and must not look like loss on the link to the receiver. */
        uint32_t seq = sent;
        buf[0] = seq >> 24;
        buf[1] = seq >> 16;
        buf[2] = seq >> 8;
        buf[3] = seq;
        for (int i = 0; i < 8; i++) {
            buf[4 + i] = (uint8_t)((uint64_t)now >> (56 - 8 * i));
        }
        if (sendto(fd, buf, (size_t)size, 0, (struct sockaddr *)&a, sizeof(a)) == size) {
            sent++;
        } else {
            last_errno = errno;
            if (errno == ENOMEM) {
                e_nomem++;
            } else if (errno == EAGAIN) {
                e_again++;
            } else {
                e_other++;
            }
            if (!step) {
                vTaskDelay(1);      /* flat out: let the queue drain instead of spinning on errors */
            }
        }
    }
    int64_t us = esp_timer_get_time() - t0;
    close(fd);
    heap_caps_free(buf);
    console_ok("udpblast sent %lu of %lu datagrams of %d bytes in %lld ms = %.2f Mbit/s offered %d kbit/s "
               "failed nomem %lu again %lu other %lu (last errno %d)",
               (unsigned long)sent, (unsigned long)(sent + e_nomem + e_again + e_other), size, (long long)(us / 1000),
               us ? (double)sent * size * 8 / (double)us : 0.0, kbps, (unsigned long)e_nomem, (unsigned long)e_again,
               (unsigned long)e_other, last_errno);
}

/* tcpsink PORT [SECONDS]: accept one connection and read until it closes; report the rate.
 * On a PC: head -c 50M /dev/zero | nc -N <tab5> PORT */
static void cmd_tcpsink(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: tcpsink PORT [SECONDS]");
        return;
    }
    int secs = argc > 2 ? atoi(argv[2]) : 20;
    int ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(argv[1])), .sin_addr.s_addr = 0};
    struct timeval tv = {.tv_sec = secs};
    setsockopt(ls, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 1)) {
        close(ls);
        console_err("listen failed");
        return;
    }
    console_line("listening");
    int fd = accept(ls, NULL, NULL);
    close(ls);
    if (fd < 0) {
        console_err("nobody connected");
        return;
    }
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t *buf = heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
    uint64_t total = 0;
    int64_t t0 = esp_timer_get_time();
    int n;
    while (buf && (n = recv(fd, buf, 16384, 0)) > 0) {
        total += (uint64_t)n;
    }
    int64_t us = esp_timer_get_time() - t0;
    close(fd);
    heap_caps_free(buf);
    console_ok("tcpsink %llu bytes in %lld ms = %.2f Mbit/s", (unsigned long long)total, (long long)(us / 1000),
               us ? (double)total * 8 / (double)us : 0.0);
}

void net_register_cmds(void)
{
    net_trace_init();
    console_register("tcpsink", "tcpsink PORT [SECONDS]: receive throughput test", cmd_tcpsink);
    console_register("tcpblast", "tcpblast HOST PORT [SECONDS] [CHUNK] [psram|internal] [SNDBUF]: send throughput test",
                     cmd_tcpblast);
    console_register("udpblast", "udpblast HOST PORT [SECONDS] [KBPS] [SIZE]: paced UDP send test (tools/udp_sink.py)",
                     cmd_udpblast);
    console_register("netif", "netif: the interface the app uses, and the extra interfaces", cmd_netif);
    console_register("wifi", "wifi [scan | saved | connect <ssid> [pass] | forget | ant [int|ext] | radio [auto|c6|c5] [ssid]]: "
                     "Wi-Fi status and setup", cmd_wifi);
}
