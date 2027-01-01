/* The functions net.c names and test_net_leave.c never reaches: calling one ends the test. No header
 * is included, so their real types do not matter. */
#include <stdio.h>
#include <stdlib.h>
#define U(f) void f(void); void f(void) { fprintf(stderr, "FAIL: " #f "() called\n"); exit(1); }
U(board_rtc_set) U(board_set_ext_antenna) U(cfg_erase) U(cfg_get_int) U(cfg_get_shared)
U(cfg_is_shared) U(cfg_set_str) U(esp_event_handler_instance_register) U(esp_event_loop_create_default)
U(esp_event_post) U(esp_hosted_connect_to_slave) U(esp_hosted_get_coprocessor_fwversion)
U(esp_netif_create_default_wifi_sta) U(esp_netif_get_handle_from_ifkey) U(esp_netif_get_route_prio)
U(esp_netif_init) U(esp_netif_set_hostname) U(esp_netif_sntp_init) U(esp_timer_create)
U(esp_timer_start_periodic) U(esp_wifi_get_max_tx_power) U(esp_wifi_init) U(esp_wifi_scan_get_ap_records)
U(esp_wifi_scan_start) U(esp_wifi_set_max_tx_power) U(esp_wifi_set_mode) U(esp_wifi_set_protocol)
U(esp_wifi_set_ps) U(esp_wifi_set_storage) U(esp_wifi_sta_get_ap_info) U(esp_wifi_sta_get_negotiated_phymode)
U(esp_wifi_start) U(net_ap_merge) U(net_ap_sort)
U(net_c5_start) U(net_eth_ip) U(net_eth_state) U(net_extra_addr) U(net_extra_best)
U(net_extra_live) U(net_extra_mdns) U(net_extra_netif) U(vTaskDelete)
U(xEventGroupCreate) U(xEventGroupWaitBits) U(xSemaphoreCreateMutex) U(xSemaphoreGive) U(xSemaphoreTake)
U(xTaskCreate) U(heap_caps_malloc) U(heap_caps_calloc) U(net_c5_state) U(sapp_networks_get)
U(net_addr_down) U(net_addr_info) U(net_addr_note) U(net_addr_tick) U(net_addr_up) U(net_addr_watch) U(sn_ntp_ok)
