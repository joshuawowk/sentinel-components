/* sapp_usbserial: the port the app has open is left alone by usbser_open_if_free(), and the
 * sapp_radio search writes to and closes only its own (usbser_lock_token()). */
#include <string.h>
#include "../../sapp_usbserial/usbserial.c"
#include "t.h"

/* Devices at addresses 3 and 4; one handle at a time, as sapp_usbserial uses them. */
static uint16_t dev_vid[8], dev_pid[8];
struct fake_dev { uint8_t addr; };
static struct fake_dev devs[8];
static int opens, closes;
static int s_itf;                           /* the interface the last CDC-ACM open asked for */

int64_t esp_timer_get_time(void) { return 0; }

static esp_err_t open_dev(uint16_t vid, uint16_t pid, uint8_t addr, cdc_acm_dev_hdl_t *h)
{
    for (uint8_t a = 1; a < 8; a++) {
        if (dev_vid[a] == vid && dev_pid[a] == pid && (!addr || addr == a)) {
            struct cdc_dev_s *d = calloc(1, sizeof(*d));
            devs[a].addr = a;
            d->dev_hdl = &devs[a];
            *h = d;
            opens++;
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t cdc_acm_host_open(const cdc_acm_host_open_config_t *c, cdc_acm_dev_hdl_t *h)
{
    s_itf = c->interface_idx;
    return open_dev(c->vid, c->pid, c->dev_addr, h);
}

esp_err_t cdc_acm_host_close(cdc_acm_dev_hdl_t h)
{
    free(h);
    closes++;
    return ESP_OK;
}

/* Bridges are not opened here. */
esp_err_t cp210x_vcp_open(uint16_t pid, uint8_t intf, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *h)
{
    (void)intf;
    (void)c;
    return open_dev(VID_SILABS, pid, 0, h);
}

esp_err_t ch34x_vcp_open(uint16_t pid, uint8_t intf, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *h)
{
    (void)intf;
    (void)c;
    return open_dev(VID_WCH, pid, 0, h);
}

esp_err_t cdc_acm_host_send_custom_request(cdc_acm_dev_hdl_t h, uint8_t type, uint8_t req, uint16_t value,
                                           uint16_t index, uint16_t len, uint8_t *data)
{
    (void)h;
    (void)type;
    (void)req;
    (void)value;
    (void)index;
    (void)len;
    (void)data;
    return ESP_OK;
}

esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *out)
{
    *out = (usb_device_info_t){.dev_addr = d->addr};
    return ESP_OK;
}

/* Used by the device list only, which this test does not run. */
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *dev)
{
    (void)c;
    (void)addr;
    (void)dev;
    return ESP_FAIL;
}
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out)
{
    (void)d;
    (void)out;
    return ESP_FAIL;
}
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out)
{
    (void)d;
    (void)out;
    return ESP_FAIL;
}
esp_err_t usb_host_device_addr_list_fill(int cap, uint8_t *list, int *n)
{
    (void)cap;
    (void)list;
    *n = 0;
    return ESP_OK;
}

static usbser_port_t port(uint8_t addr, uint16_t vid, uint16_t pid, const char *chip)
{
    usbser_port_t p = {.addr = addr, .vid = vid, .pid = pid};
    snprintf(p.chip, sizeof(p.chip), "%s", chip);
    dev_vid[addr] = vid;
    dev_pid[addr] = pid;
    return p;
}

int main(void)
{
    const usbser_line_t line = USBSER_LINE_8N1(115200);
    CHECK(usbser_start() == ESP_OK);

    /* the app's port is not taken */
    memset(dev_vid, 0, sizeof(dev_vid));
    usbser_port_t mine = port(3, 0x0525, 0xa4a7, "CDC-ACM");
    usbser_port_t c5 = port(4, 0x303a, 0x1001, "CDC-ACM");
    uint32_t token = 0, mine_token;
    CHECK(usbser_open(&mine, &line, NULL) == ESP_OK);      /* opened after the radio saw it free */
    mine_token = usbser_token();
    int was = closes;
    CHECK(usbser_open_if_free(&c5, &line, NULL, &token) == ESP_ERR_INVALID_STATE);
    CHECK(closes == was && s_hdl->dev_hdl->addr == 3 && usbser_token() == mine_token);
    usbser_close();

    /* the radio's open, then the app takes the port over */
    CHECK(usbser_open_if_free(&c5, &line, NULL, &token) == ESP_OK && s_hdl->dev_hdl->addr == 4);
    CHECK(usbser_lock_token(token) && s_itf == 0);
    usbser_unlock();
    CHECK(usbser_open(&mine, &line, NULL) == ESP_OK);
    CHECK(!usbser_lock_token(token));                      /* not ours: not to be written or closed */
    CHECK(s_lock->depth == 0);
    usbser_close();
    CHECK(!usbser_lock_token(usbser_token()) && s_lock->depth == 0);
    /* a port that is not the device's first interface (#205): both ways to open take it from the list */
    c5.itf = 2;
    CHECK(usbser_open_if_free(&c5, &line, NULL, &token) == ESP_OK && s_itf == 2);
    usbser_close();
    CHECK(usbser_open(&c5, &line, NULL) == ESP_OK && s_itf == 2);
    usbser_close();
    CHECK(opens == closes);
    return DONE();
}
