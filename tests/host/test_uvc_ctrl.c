/*
 * usb_host_uvc's control requests (uvc_host.c, included) to a camera that answers late or never.
 *
 * The USB host library is modelled where it matters: a request that is not answered stays in flight until the camera
 * answers or is unplugged, endpoint 0 cannot be halted by a client, and closing a device with a request in flight is
 * the assert in usbh_dev_close() (counted here). Time is simulated: a wait runs the answers that are due, as the
 * driver's own task would.
 */
#include <string.h>
#include "t.h"
#include "../../usb_host_uvc/uvc_host.c"

/* ---- time and FreeRTOS */
static uint32_t s_now;
static int s_crit, s_in_cb;
void fake_crit(int by) { s_crit += by; CHECK(s_crit == 0 || s_crit == 1); }
static bool run_next(uint32_t until);

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    CHECK(s_crit == 0);
    uint32_t until = wait == portMAX_DELAY ? s_now + 1000000 : s_now + wait;
    while (!s->count && !s_in_cb && run_next(until)) {
    }
    if (s->count) {
        s->count--;
        return pdTRUE;
    }
    s_now = until;
    CHECK(wait != portMAX_DELAY);               /* waits for ever */
    return pdFALSE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    if (s->count) {
        CHECK(!s->mutex);
        return pdFALSE;
    }
    s->count = 1;
    return pdTRUE;
}
static SemaphoreHandle_t new_sem(int count, bool mutex)
{
    SemaphoreHandle_t s = calloc(1, sizeof(*s));
    s->count = count;
    s->mutex = mutex;
    return s;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return new_sem(1, true); }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return new_sem(0, false); }
void vSemaphoreDelete(SemaphoreHandle_t s) { free(s); }
EventGroupHandle_t xEventGroupCreate(void) { return calloc(1, sizeof(EventBits_t)); }
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t b) { return *g |= b; }
EventBits_t xEventGroupGetBits(EventGroupHandle_t g) { return *g; }
EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t b, BaseType_t c, BaseType_t a, TickType_t w)
{
    (void)c, (void)a, (void)w;
    return *g & b;
}
void vEventGroupDelete(EventGroupHandle_t g) { free(g); }
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t stack, void *arg, unsigned prio,
                                   TaskHandle_t *out, int core)
{
    (void)fn, (void)name, (void)stack, (void)arg, (void)prio, (void)core;
    *out = &s_now;
    return pdTRUE;
}
void vTaskDelete(TaskHandle_t t) { (void)t; }
void vTaskDelay(TickType_t t)
{
    uint32_t until = s_now + t;
    while (!s_in_cb && run_next(until)) {
    }
    s_now = until;
}
void vTaskSetTimeOutState(TimeOut_t *t) { t->start = s_now; }
BaseType_t xTaskCheckForTimeOut(TimeOut_t *t, TickType_t *left) { return s_now - t->start >= *left; }

/* ---- the USB host library and up to two cameras */
#define NEVER UINT32_MAX
struct fake_dev {
    bool plugged, open, claimed;
    uint8_t mark;                               /* its data is this byte, plus the number of the request */
    uint32_t answer_ms;                         /* how long the next requests take */
    usb_transfer_t *pending;
    uint32_t due;
    int requests;
};
static struct fake_dev s_dev[3];                /* by address: 1 and 2 */
static int s_crashes;                           /* closed with a request in flight */

static void give_back(struct fake_dev *d, usb_transfer_status_t status)
{
    usb_transfer_t *t = d->pending;
    d->pending = NULL;
    t->status = status;
    t->actual_num_bytes = status == USB_TRANSFER_STATUS_COMPLETED ? t->num_bytes : 0;
    if (status == USB_TRANSFER_STATUS_COMPLETED && (t->data_buffer[0] & USB_BM_REQUEST_TYPE_DIR_IN)) {
        memset(t->data_buffer + 8, d->mark + d->requests, (size_t)t->num_bytes - 8);
    }
    s_in_cb++;
    t->callback(t);
    s_in_cb--;
}
/* The next answer that is due up to `until`, if there is one. */
static bool run_next(uint32_t until)
{
    struct fake_dev *next = NULL;
    for (int i = 1; i < 3; i++) {
        struct fake_dev *d = &s_dev[i];
        if (d->pending && d->due != NEVER && d->due <= until && (!next || d->due < next->due)) {
            next = d;
        }
    }
    if (!next) {
        return false;
    }
    s_now = next->due > s_now ? next->due : s_now;
    give_back(next, USB_TRANSFER_STATUS_COMPLETED);
    return true;
}
static void plug(int addr, uint8_t mark, uint32_t answer_ms)
{
    s_dev[addr] = (struct fake_dev){.plugged = true, .mark = mark, .answer_ms = answer_ms};
}
static void unplug(int addr)
{
    s_dev[addr].plugged = false;
    if (s_dev[addr].pending) {
        give_back(&s_dev[addr], USB_TRANSFER_STATUS_NO_DEVICE);
    }
}
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t c, usb_transfer_t *t)
{
    (void)c;
    for (int i = 1; i < 3; i++) {
        if (s_dev[i].pending == t) {
            return ESP_ERR_NOT_FINISHED;
        }
    }
    struct fake_dev *d = t->device_handle;
    CHECK(d->open && !d->pending);
    d->pending = t;
    d->requests++;
    d->due = d->answer_ms == NEVER ? NEVER : s_now + d->answer_ms;
    return ESP_OK;
}
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *out)
{
    (void)c;
    if (!s_dev[addr].plugged || s_dev[addr].open) {
        return ESP_ERR_INVALID_STATE;
    }
    s_dev[addr].open = true;
    *out = &s_dev[addr];
    return ESP_OK;
}
esp_err_t usb_host_device_close(usb_host_client_handle_t c, usb_device_handle_t d)
{
    (void)c;
    CHECK(s_crit == 0);
    if (d->claimed || !d->open) {
        return ESP_ERR_INVALID_STATE;
    }
    s_crashes += d->pending != NULL;
    d->open = false;
    return ESP_OK;
}
esp_err_t usb_host_device_addr_list_fill(int n, uint8_t *list, int *out)
{
    *out = 0;
    for (uint8_t i = 1; i < 3 && *out < n; i++) {
        if (s_dev[i].plugged) {
            list[(*out)++] = i;
        }
    }
    return ESP_OK;
}
esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *out)
{
    out->dev_addr = (uint8_t)(d - s_dev);
    return ESP_OK;
}
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out)
{
    static const usb_device_desc_t desc = {.idVendor = 1, .idProduct = 2};
    (void)d;
    *out = &desc;
    return ESP_OK;
}
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out)
{
    static const usb_config_desc_t desc;
    (void)d;
    *out = &desc;
    return ESP_OK;
}
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i, uint8_t alt)
{
    (void)c, (void)i, (void)alt;
    d->claimed = true;
    return ESP_OK;
}
esp_err_t usb_host_interface_release(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i)
{
    (void)c, (void)i;
    d->claimed = false;
    return ESP_OK;
}
static usb_host_client_handle_t s_client;
esp_err_t usb_host_client_register(const usb_host_client_config_t *c, usb_host_client_handle_t *out)
{
    (void)c;
    *out = s_client = calloc(1, sizeof(*s_client));
    return ESP_OK;
}
esp_err_t usb_host_client_deregister(usb_host_client_handle_t c)
{
    CHECK(!s_dev[1].open && !s_dev[2].open);    /* ESP_ERROR_CHECK() in the driver would abort */
    free(c);
    return ESP_OK;
}
esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, TickType_t w) { (void)c, (void)w; return ESP_OK; }
esp_err_t usb_host_client_unblock(usb_host_client_handle_t c) { (void)c; return ESP_OK; }
/* usbh_ep_get_handle(): endpoint 0 is the library's own */
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep) { (void)d; return ep & 15 ? ESP_OK : ESP_ERR_INVALID_ARG; }
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep) { return usb_host_endpoint_halt(d, ep); }
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep) { return usb_host_endpoint_halt(d, ep); }
esp_err_t usb_host_endpoint_reset_data_toggle(usb_device_handle_t d, uint8_t ep) { return usb_host_endpoint_halt(d, ep); }
esp_err_t usb_host_transfer_alloc(size_t size, int isoc, usb_transfer_t **out)
{
    (void)isoc;
    *out = calloc(1, sizeof(**out));
    (*out)->data_buffer = calloc(1, size);
    (*out)->data_buffer_size = size;
    return ESP_OK;
}
esp_err_t usb_host_transfer_free(usb_transfer_t *t)
{
    for (int i = 1; t && i < 3; i++) {
        CHECK(s_dev[i].pending != t);
    }
    if (t) {
        free(t->data_buffer);
        free(t);
    }
    return ESP_OK;
}
esp_err_t usb_host_transfer_submit(usb_transfer_t *t) { (void)t; return ESP_OK; }
const usb_standard_desc_t *usb_parse_next_descriptor_of_type(const usb_standard_desc_t *d, uint16_t total, uint8_t type, int *offset)
{
    (void)d, (void)total, (void)type, (void)offset;
    return NULL;
}

/* ---- the driver's other files: one bulk stream on interface 1, endpoint 0x81 */
void isoc_transfer_callback(usb_transfer_t *t) { (void)t; }
void bulk_transfer_callback(usb_transfer_t *t) { (void)t; }
bool uvc_desc_is_uvc_device(const usb_config_desc_t *c) { (void)c; return true; }
esp_err_t uvc_desc_get_streaming_interface_num(const usb_config_desc_t *c, uint8_t i, const uvc_host_stream_format_t *f,
                                               uint16_t *bcd, uint8_t *n)
{
    (void)c, (void)i, (void)f;
    *bcd = 0x0110;
    *n = 1;
    return ESP_OK;
}
esp_err_t uvc_desc_get_streaming_intf_and_ep(const usb_config_desc_t *c, uint8_t n, uint16_t max,
                                             const usb_intf_desc_t **intf, const usb_ep_desc_t **ep)
{
    static const usb_intf_desc_t i = {.bInterfaceNumber = 1};
    static const usb_ep_desc_t e = {.bEndpointAddress = 0x81, .bmAttributes = 2, .wMaxPacketSize = 512};
    (void)c, (void)n, (void)max;
    *intf = &i;
    *ep = &e;
    return ESP_OK;
}
const uvc_vc_header_desc_t *uvc_desc_get_control_interface_header(const usb_config_desc_t *c, uint8_t i, uint8_t *n)
{
    static const uvc_vc_header_desc_t h;
    (void)c, (void)i;
    *n = 0;
    return &h;
}
esp_err_t uvc_desc_get_frame_list(const usb_config_desc_t *c, uint8_t i, uvc_host_frame_info_t (*l)[], size_t *n)
{
    (void)c, (void)i, (void)l, (void)n;
    return ESP_OK;
}
esp_err_t uvc_frame_allocate(uvc_stream_t *s, int n, size_t size, uint32_t caps, uint8_t **user)
{
    (void)s, (void)n, (void)size, (void)caps, (void)user;
    return ESP_OK;
}
void uvc_frame_free(uvc_stream_t *s) { (void)s; }
bool uvc_frame_are_all_returned(uvc_stream_t *s) { (void)s; return true; }
void uvc_frame_format_update(uvc_stream_t *s, const uvc_host_stream_format_t *f) { (void)s, (void)f; }
esp_err_t uvc_host_frame_return(uvc_host_stream_hdl_t s, uvc_host_frame_t *f) { (void)s, (void)f; return ESP_OK; }

static esp_err_t get(uvc_host_stream_hdl_t s, uint8_t *byte)
{
    return uvc_host_usb_ctrl(s, USB_BM_REQUEST_TYPE_DIR_IN | 0x21, 0x81, 0x0100, 1, 1, byte);
}
/* As uvc_control.c: get, set, get; only the last one's result counts. */
esp_err_t uvc_host_stream_control_probe(uvc_host_stream_hdl_t s, uvc_host_stream_format_t *f, uvc_vs_ctrl_t *r)
{
    uint8_t b = 0;
    (void)f;
    memset(r, 0, sizeof(*r));
    get(s, &b);
    uvc_host_usb_ctrl(s, 0x21, 1, 0x0100, 1, 1, &b);
    return get(s, &b);
}
esp_err_t uvc_host_stream_control_commit(uvc_host_stream_hdl_t s, const uvc_host_stream_format_t *f) { (void)s, (void)f; return ESP_OK; }

/* ---- the cases */
static esp_err_t open_cam(int addr, uvc_host_stream_hdl_t *s)
{
    uvc_host_stream_config_t cfg = {.usb = {.dev_addr = (uint8_t)addr}, .vs_format = {.h_res = 640, .v_res = 480},
                                    .advanced = {.number_of_frame_buffers = 3, .number_of_urbs = 4}};
    return uvc_host_stream_open(&cfg, 500, s);
}
/* The camera answers, and with the data of the request that was asked. */
static bool answers(int addr, uvc_host_stream_hdl_t s)
{
    uint8_t b = 0;
    return s && get(s, &b) == ESP_OK && b == s_dev[addr].mark + s_dev[addr].requests;
}
static void start(void)
{
    memset(s_dev, 0, sizeof(s_dev));
    s_crashes = 0;
    CHECK(uvc_host_install(NULL) == ESP_OK);
}
static void finish(void)
{
    unplug(1);
    unplug(2);
    CHECK(s_crashes == 0);
    CHECK(!s_dev[1].open && !s_dev[2].open);
    CHECK(uvc_host_uninstall() == ESP_OK);
}

static void test_good_camera(void)
{
    uvc_host_stream_hdl_t s;
    start();
    plug(1, 10, 5);
    CHECK(open_cam(1, &s) == ESP_OK && answers(1, s) && answers(1, s));
    CHECK(uvc_host_stream_close(s) == ESP_OK && !s_dev[1].open);
    CHECK(open_cam(1, &s) == ESP_OK && answers(1, s) && uvc_host_stream_close(s) == ESP_OK);
    finish();
}

/* Never an answer: opening fails in bounded time, again and again, and nothing is closed under the request. Once it
 * is unplugged the next camera works. */
static void test_silent_camera(void)
{
    uvc_host_stream_hdl_t s;
    start();
    plug(1, 10, NEVER);
    uint32_t t0 = s_now;
    CHECK(open_cam(1, &s) == ESP_ERR_TIMEOUT && !s);
    CHECK(s_now - t0 >= 5000 && s_now - t0 <= 6500);
    CHECK(s_crashes == 0 && s_dev[1].open);
    t0 = s_now;
    CHECK(open_cam(1, &s) == ESP_ERR_NOT_FOUND && s_now - t0 < 1000);
    CHECK(uvc_host_uninstall() == ESP_ERR_NOT_FINISHED);
    unplug(1);
    CHECK(!s_dev[1].open);
    plug(2, 90, 5);
    CHECK(open_cam(2, &s) == ESP_OK && answers(2, s) && answers(2, s));
    CHECK(uvc_host_stream_close(s) == ESP_OK);
    finish();
}

/* The answer comes after the 5 s: while the device waits to be closed (5.5 s), or after that (9 s). */
static void test_late_answer(void)
{
    static const uint32_t after[] = {5500, 9000};
    for (int i = 0; i < 2; i++) {
        uvc_host_stream_hdl_t s;
        start();
        plug(1, 10, after[i]);
        CHECK(open_cam(1, &s) == ESP_ERR_TIMEOUT);
        CHECK(s_dev[1].open == (i == 1));
        s_dev[1].answer_ms = 5;
        vTaskDelay(5000);
        CHECK(!s_dev[1].open);
        CHECK(open_cam(1, &s) == ESP_OK && answers(1, s) && answers(1, s));
        CHECK(uvc_host_stream_close(s) == ESP_OK);
        finish();
    }
}

/* An open stream, one late answer: the next request gets its own data, not that of the late one. */
static void test_late_answer_open_stream(void)
{
    uvc_host_stream_hdl_t s;
    uint8_t b;
    start();
    plug(1, 10, 5);
    CHECK(open_cam(1, &s) == ESP_OK);
    s_dev[1].answer_ms = 5200;
    CHECK(get(s, &b) == ESP_ERR_TIMEOUT);
    s_dev[1].answer_ms = 5;
    CHECK(get(s, &b) == ESP_ERR_TIMEOUT);       /* still out: not sent */
    vTaskDelay(300);
    CHECK(answers(1, s) && answers(1, s));
    CHECK(uvc_host_stream_close(s) == ESP_OK && !s_dev[1].open);
    finish();
}

/* The camera goes silent while it streams; the app closes the stream, the user unplugs it. */
static void test_silent_at_close(void)
{
    uvc_host_stream_hdl_t s;
    uint8_t b;
    start();
    plug(1, 10, 5);
    CHECK(open_cam(1, &s) == ESP_OK);
    s_dev[1].answer_ms = NEVER;
    CHECK(get(s, &b) == ESP_ERR_TIMEOUT);
    uint32_t t0 = s_now;
    CHECK(uvc_host_stream_close(s) == ESP_OK && s_now - t0 <= 1100);
    CHECK(uvc_host_stream_close(s) == ESP_OK);  /* gone: nothing to do */
    finish();
}

int main(void)
{
    test_good_camera();
    test_silent_camera();
    test_late_answer();
    test_late_answer_open_stream();
    test_silent_at_close();
    return DONE();
}
