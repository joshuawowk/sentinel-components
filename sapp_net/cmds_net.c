#include <string.h>
#include "sapp_console.h"
#include "sapp_net.h"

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
    char ip[16], c6[24];
    net_ip(ip);
    net_c6_version(c6, sizeof(c6));
    console_ok("wifi %s ssid \"%s\" ip %s rssi %d c6 %s host %s", names[net_state()], net_ssid(), ip[0] ? ip : "-",
               net_rssi(), c6[0] ? c6 : "-", net_hostname());
}

void net_register_cmds(void)
{
    console_register("wifi", "wifi [scan | connect <ssid> [pass] | forget]: Wi-Fi status and setup", cmd_wifi);
}
