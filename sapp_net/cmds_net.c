#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "sapp_console.h"
#include "sapp_net.h"
#include "esp_wifi.h"

/* wifi [scan | connect <ssid> [pass] | forget] */
static void cmd_wifi(int argc, char **argv)
{
    static const char *const names[] = {"off", "idle", "connecting", "connected", "failed"};
    if (argc >= 2 && !strcmp(argv[1], "scan")) {
        static net_ap_t aps[24];
        int n = net_scan(aps, 24);
        for (int i = 0; i < n; i++) {
            console_line("ap %4d %s%s \"%s\"", aps[i].rssi, aps[i].secure ? "secure" : "open", aps[i].known ? " known" : "",
                         aps[i].ssid);
        }
        console_ok("%d networks", n);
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
    if (net_state() == NET_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        wifi_phy_mode_t pm = 0;
        esp_wifi_sta_get_negotiated_phymode(&pm);
        console_line("ap %02x:%02x:%02x:%02x:%02x:%02x channel %d second %d rssi %d phy b%d g%d n%d ax%d lr%d negotiated %d",
                     ap.bssid[0], ap.bssid[1], ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5], ap.primary,
                     ap.second, ap.rssi, ap.phy_11b, ap.phy_11g, ap.phy_11n, ap.phy_11ax, ap.phy_lr, (int)pm);
    }
    char ip[16], c6[24];
    net_ip(ip);
    net_c6_version(c6, sizeof(c6));
    console_ok("wifi %s ssid \"%s\" ip %s rssi %d c6 %s host %s", names[net_state()], net_ssid(), ip[0] ? ip : "-",
               net_rssi(), c6[0] ? c6 : "-", net_hostname());
}

/*
 * tcpblast HOST PORT [SECONDS] [CHUNK] [psram|internal]
 * Send as fast as possible to HOST:PORT (e.g. `nc -l PORT >/dev/null` on a PC) and report
 * the rate: a measure of what the Wi-Fi link through the C6 can carry for video.
 */
static void cmd_tcpblast(int argc, char **argv)
{
    if (argc < 3) {
        console_err("usage: tcpblast HOST PORT [SECONDS] [CHUNK] [psram|internal]");
        return;
    }
    int secs = argc > 3 ? atoi(argv[3]) : 5, chunk = argc > 4 ? atoi(argv[4]) : 16384;
    bool internal = argc > 5 && !strcmp(argv[5], "internal");
    if (chunk < 512 || chunk > 65536 || secs < 1 || secs > 60) {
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
    console_ok("tcpblast %llu bytes in %lld ms = %.2f Mbit/s (chunk %d, %s)", (unsigned long long)total,
               (long long)(us / 1000), us ? (double)total * 8 / (double)us : 0.0, chunk, internal ? "internal" : "psram");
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
    console_register("tcpsink", "tcpsink PORT [SECONDS]: receive throughput test", cmd_tcpsink);
    console_register("tcpblast", "tcpblast HOST PORT [SECONDS] [CHUNK] [psram|internal]: send throughput test",
                     cmd_tcpblast);
    console_register("wifi", "wifi [scan | connect <ssid> [pass] | forget]: Wi-Fi status and setup", cmd_wifi);
}
