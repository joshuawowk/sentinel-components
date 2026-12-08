/*
 * OpenThread's Spinel interface over sapp_usbserial (the USB link, CONFIG_SAPP_THREAD_LINK_USB).
 *
 * ESP-IDF 6.1's OpenThread host knows two RCP links, a native UART and SPI, and picks the class at
 * compile time (src/port/esp_openthread_radio_spinel.cpp holds a static
 * SpinelInterfaceAdapter<UartSpinelInterface>). There is no hook to give it another one. So with
 * CONFIG_OPENTHREAD_RADIO_SPINEL_UART on, this file defines the methods of
 * esp::radio_spinel::UartSpinelInterface itself, against ESP-IDF's own header, and does the I/O on the
 * USB serial port instead of a UART:
 *
 * - The component is linked whole (WHOLE_ARCHIVE in CMakeLists.txt), so these definitions are in the
 *   link before libopenthread.a is searched and its esp_radio_spinel_uart_interface.cpp.obj is never
 *   pulled in. If it were, the link would fail on duplicate symbols: it cannot pass with the wrong one.
 *   CI's thread_host build checks the map file for it as well.
 * - The class layout is ESP-IDF's: the members are left as they are and the state lives in thread.c.
 * - Framing is spinel_link.c's HDLC-lite, the code the host tests run.
 * - The main loop sleeps in select(); received bytes wake it through an eventfd (thread.c).
 * - HardwareReset: there is no reset wire to the C5. OpenThread's driver resets the RCP with Spinel's
 *   CMD_RESET first and asks for a hardware reset only when that fails.
 */
#include "sdkconfig.h"

#if CONFIG_SAPP_THREAD_LINK_USB && CONFIG_OPENTHREAD_RADIO_SPINEL_UART

#include <string.h>
#include <sys/select.h>

#include "esp_log.h"
#include "esp_openthread_types.h"
#include "esp_radio_spinel_uart_interface.hpp"
#include "lib/spinel/spinel.h"
#include "spinel_link.h"
#include "thread_link.h"

static const char *TAG = "sth_usb";

/* The constants spinel_link.c uses on its own must be OpenThread's (compared as int: they are different enums). */
#define SAME(a, b) static_assert((int)(a) == (int)(b), #a " is not " #b)
SAME(STL_HOST_PROTOCOL_MAJOR, SPINEL_PROTOCOL_VERSION_THREAD_MAJOR);
SAME(STL_HOST_PROTOCOL_MINOR, SPINEL_PROTOCOL_VERSION_THREAD_MINOR);
SAME(STL_HOST_RCP_API, SPINEL_RCP_API_VERSION);
SAME(STL_HOST_MIN_RCP_API, SPINEL_MIN_HOST_SUPPORTED_RCP_API_VERSION);
SAME(STL_CMD_RESET, SPINEL_CMD_RESET);
SAME(STL_CMD_PROP_VALUE_GET, SPINEL_CMD_PROP_VALUE_GET);
SAME(STL_CMD_PROP_VALUE_IS, SPINEL_CMD_PROP_VALUE_IS);
SAME(STL_PROP_LAST_STATUS, SPINEL_PROP_LAST_STATUS);
SAME(STL_PROP_PROTOCOL_VERSION, SPINEL_PROP_PROTOCOL_VERSION);
SAME(STL_PROP_NCP_VERSION, SPINEL_PROP_NCP_VERSION);
SAME(STL_PROP_CAPS, SPINEL_PROP_CAPS);
SAME(STL_PROP_RCP_API_VERSION, SPINEL_PROP_RCP_API_VERSION);
SAME(STL_PROP_RCP_MIN_HOST_API_VERSION, SPINEL_PROP_RCP_MIN_HOST_API_VERSION);
SAME(STL_PROP_RADIO_CAPS, SPINEL_PROP_RADIO_CAPS);
SAME(STL_CAP_CONFIG_RADIO, SPINEL_CAP_CONFIG_RADIO);
SAME(STL_CAP_RCP_API_VERSION, SPINEL_CAP_RCP_API_VERSION);
SAME(STL_CAP_RCP_MIN_HOST_API_VERSION, SPINEL_CAP_RCP_MIN_HOST_API_VERSION);
SAME(STL_STATUS_RESET_FIRST, SPINEL_STATUS_RESET__BEGIN);
SAME(STL_STATUS_RESET_LAST, SPINEL_STATUS_RESET__END - 1);
SAME(STL_RESET_STACK, SPINEL_RESET_STACK);
#undef SAME

namespace {
constexpr size_t kMaxFrame = ot::Spinel::SpinelInterface::kMaxFrameSize;
uint8_t s_dec_buf[kMaxFrame];
uint8_t s_tx_buf[STL_HDLC_MAX(kMaxFrame)];
stl_hdlc_dec_t s_dec;
} // namespace

namespace esp {
namespace radio_spinel {

UartSpinelInterface::UartSpinelInterface(void)
    : m_receiver_frame_callback(nullptr)
    , m_receiver_frame_context(nullptr)
    , m_receive_frame_buffer(nullptr)
    , m_uart_rx_buffer(nullptr)
    , m_uart_fd(-1)
    , mRcpFailureHandler(nullptr)
    , mUartInitHandler(nullptr)
    , mUartDeinitHandler(nullptr)
{
    memset(&mInterfaceMetrics, 0, sizeof(mInterfaceMetrics));
}

UartSpinelInterface::~UartSpinelInterface(void)
{
    Deinit();
}

otError UartSpinelInterface::Init(ReceiveFrameCallback aCallback, void *aCallbackContext, RxFrameBuffer &aFrameBuffer)
{
    m_receiver_frame_callback = aCallback;
    m_receiver_frame_context = aCallbackContext;
    m_receive_frame_buffer = &aFrameBuffer;
    stl_hdlc_dec_init(&s_dec, s_dec_buf, sizeof(s_dec_buf));
    memset(&mInterfaceMetrics, 0, sizeof(mInterfaceMetrics));
    return OT_ERROR_NONE;
}

void UartSpinelInterface::Deinit(void)
{
    m_receiver_frame_callback = nullptr;
    m_receiver_frame_context = nullptr;
    m_receive_frame_buffer = nullptr;
}

esp_err_t UartSpinelInterface::Enable(const esp_radio_spinel_uart_config_t &radio_uart_config)
{
    (void)radio_uart_config;
    return sth_link_fd() >= 0 ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t UartSpinelInterface::Enable(const esp_openthread_uart_config_t &radio_uart_config)
{
    (void)radio_uart_config;    /* the port is sapp_thread's, opened before OpenThread starts */
    return sth_link_fd() >= 0 ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t UartSpinelInterface::Disable(void)
{
    return ESP_OK;              /* sth_stop closes the port after OpenThread has stopped */
}

otError UartSpinelInterface::SendFrame(const uint8_t *aFrame, uint16_t aLength)
{
    size_t n = stl_hdlc_encode(aFrame, aLength, s_tx_buf, sizeof(s_tx_buf));
    if (!n) {
        return OT_ERROR_NO_BUFS;
    }
    if (!sth_link_send(s_tx_buf, n)) {
        ESP_LOGW(TAG, "send failed (%u bytes)", (unsigned)n);
        if (mRcpFailureHandler) {
            mRcpFailureHandler();
        }
        return OT_ERROR_FAILED;
    }
    return OT_ERROR_NONE;
}

/* Decodes what has arrived; returns the number of good frames handed to OpenThread. */
int UartSpinelInterface::TryReadAndDecode(void)
{
    /* A lambda in a member function may call the private static handler. */
    auto deliver = [](void *arg, const uint8_t *frame, size_t len) {
        HandleHdlcFrame(arg, frame && len ? OT_ERROR_NONE : OT_ERROR_PARSE);
    };
    uint8_t chunk[256];
    int frames = 0;
    size_t n;
    while ((n = sth_link_read(chunk, sizeof(chunk), 0)) > 0) {
        frames += stl_hdlc_dec_feed(&s_dec, chunk, n, deliver, this);
    }
    return frames;
}

/* A decoded frame is in s_dec_buf (len given to deliver); copy it to OpenThread's buffer. */
void UartSpinelInterface::HandleHdlcFrame(void *context, otError error)
{
    static_cast<UartSpinelInterface *>(context)->HandleHdlcFrame(error);
}

void UartSpinelInterface::HandleHdlcFrame(otError error)
{
    if (!m_receive_frame_buffer || !m_receiver_frame_callback) {
        return;
    }
    size_t len = s_dec.len >= 2 ? s_dec.len - 2 : 0;
    if (error != OT_ERROR_NONE || !len) {
        m_receive_frame_buffer->DiscardFrame();
        return;
    }
    for (size_t i = 0; i < len; i++) {
        if (m_receive_frame_buffer->WriteByte(s_dec_buf[i]) != OT_ERROR_NONE) {
            ESP_LOGW(TAG, "frame of %u bytes dropped: OpenThread's buffer is full", (unsigned)len);
            m_receive_frame_buffer->DiscardFrame();
            return;
        }
    }
    m_receiver_frame_callback(m_receiver_frame_context);
}

otError UartSpinelInterface::WaitForFrame(uint64_t aTimeoutUs)
{
    /* Called while OpenThread waits for an answer (at start, and for each synchronous property get). */
    auto deliver = [](void *arg, const uint8_t *frame, size_t len) {
        HandleHdlcFrame(arg, frame && len ? OT_ERROR_NONE : OT_ERROR_PARSE);
    };
    int64_t left_ms = (int64_t)(aTimeoutUs / 1000) + 1;
    uint8_t chunk[256];
    do {
        uint32_t wait = left_ms > 20 ? 20 : (uint32_t)left_ms;
        size_t n = sth_link_read(chunk, sizeof(chunk), wait);
        if (n && stl_hdlc_dec_feed(&s_dec, chunk, n, deliver, this) > 0) {
            TryReadAndDecode();
            return OT_ERROR_NONE;
        }
        left_ms -= wait;
    } while (left_ms > 0);
    return OT_ERROR_RESPONSE_TIMEOUT;
}

void UartSpinelInterface::UpdateFdSet(void *aMainloopContext)
{
    auto *m = static_cast<esp_openthread_mainloop_context_t *>(aMainloopContext);
    int fd = sth_link_fd();
    if (fd >= 0) {
        FD_SET(fd, &m->read_fds);
        if (fd > m->max_fd) {
            m->max_fd = fd;
        }
    }
    if (sth_link_pending()) {
        m->timeout.tv_sec = 0;
        m->timeout.tv_usec = 0;
    }
}

void UartSpinelInterface::Process(const void *aMainloopContext)
{
    (void)aMainloopContext;
    sth_link_clear_wake();
    TryReadAndDecode();
}

uint32_t UartSpinelInterface::GetBusSpeed(void) const
{
    return sth_link_baud();
}

otError UartSpinelInterface::HardwareReset(void)
{
    return OT_ERROR_NOT_IMPLEMENTED;
}

} // namespace radio_spinel
} // namespace esp

#endif
