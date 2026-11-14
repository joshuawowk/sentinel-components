#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "tc358743.h"
#include "tc358743_edid.h"
#include "tc358743_regs.h"

static const char *TAG = "tc358743";

struct tc358743 {
    tc358743_config_t cfg;
    i2c_master_dev_handle_t dev;
    bool hpd;
    int64_t ddc5v_since_us;
    bool was_sync;
};

/* ------------------------------------------------------------ registers */

esp_err_t tc358743_read(tc358743_handle_t h, uint16_t reg, int width, uint32_t *val)
{
    uint8_t a[2] = {(uint8_t)(reg >> 8), (uint8_t)reg}, d[4] = {0};
    esp_err_t e = i2c_master_transmit_receive(h->dev, a, 2, d, (size_t)width, 50);
    *val = (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24;
    return e;
}

esp_err_t tc358743_write(tc358743_handle_t h, uint16_t reg, int width, uint32_t val)
{
    uint8_t b[6] = {(uint8_t)(reg >> 8), (uint8_t)reg, (uint8_t)val, (uint8_t)(val >> 8), (uint8_t)(val >> 16),
                    (uint8_t)(val >> 24)};
    return i2c_master_transmit(h->dev, b, 2 + (size_t)width, 50);
}

static uint8_t rd8(tc358743_handle_t h, uint16_t reg)
{
    uint32_t v = 0;
    tc358743_read(h, reg, 1, &v);
    return (uint8_t)v;
}

static uint16_t rd16(tc358743_handle_t h, uint16_t reg)
{
    uint32_t v = 0;
    tc358743_read(h, reg, 2, &v);
    return (uint16_t)v;
}

static void wr8(tc358743_handle_t h, uint16_t reg, uint8_t v) { tc358743_write(h, reg, 1, v); }
static void wr16(tc358743_handle_t h, uint16_t reg, uint16_t v) { tc358743_write(h, reg, 2, v); }
static void wr32(tc358743_handle_t h, uint16_t reg, uint32_t v) { tc358743_write(h, reg, 4, v); }

static void mod8(tc358743_handle_t h, uint16_t reg, uint8_t mask, uint8_t set)
{
    wr8(h, reg, (uint8_t)((rd8(h, reg) & ~mask) | (set & mask)));
}

static void mod16(tc358743_handle_t h, uint16_t reg, uint16_t mask, uint16_t set)
{
    wr16(h, reg, (uint16_t)((rd16(h, reg) & ~mask) | (set & mask)));
}

static void pulse_reset(tc358743_handle_t h, uint16_t mask)
{
    uint16_t v = rd16(h, TC_SYSCTL);
    wr16(h, TC_SYSCTL, v | mask);
    wr16(h, TC_SYSCTL, v & (uint16_t)~mask);
}

static void sleep_mode(tc358743_handle_t h, bool on)
{
    mod16(h, TC_SYSCTL, TC_SYSCTL_SLEEP, on ? TC_SYSCTL_SLEEP : 0);
}

/* ------------------------------------------------------------ set-up pieces */

static void set_ref_clk(tc358743_handle_t h)
{
    uint32_t ref = h->cfg.refclk_hz;
    uint32_t sys_freq = ref / 10000;
    wr8(h, TC_SYS_FREQ0, (uint8_t)sys_freq);
    wr8(h, TC_SYS_FREQ1, (uint8_t)(sys_freq >> 8));
    mod8(h, TC_PHY_CTL0, TC_PHY_SYSCLK_IND, ref == 42000000 ? TC_PHY_SYSCLK_IND : 0);
    uint16_t fh_min = (uint16_t)(ref / 100000), fh_max = (uint16_t)(fh_min * 66 / 10);
    wr8(h, TC_FH_MIN0, (uint8_t)fh_min);
    wr8(h, TC_FH_MIN1, (uint8_t)(fh_min >> 8));
    wr8(h, TC_FH_MAX0, (uint8_t)fh_max);
    wr8(h, TC_FH_MAX1, (uint8_t)(fh_max >> 8));
    uint32_t lockdet = ref / 100;
    wr8(h, TC_LOCKDET_REF0, (uint8_t)lockdet);
    wr8(h, TC_LOCKDET_REF1, (uint8_t)(lockdet >> 8));
    wr8(h, TC_LOCKDET_REF2, (uint8_t)((lockdet >> 16) & 0x0F));
    mod8(h, TC_NCO_F0_MOD, TC_NCO_F0_MOD_MASK, ref == 27000000 ? TC_NCO_F0_MOD_27MHZ : 0);
    /* The CEC clock default suits 42 MHz; scale it (CEC itself is not used). */
    uint16_t cec = (uint16_t)(656 * sys_freq / 4200);
    wr16(h, TC_CECHCLK, cec);
    wr16(h, TC_CECLCLK, cec);
}

static void set_hdmi_phy(tc358743_handle_t h)
{
    mod8(h, TC_PHY_EN, TC_ENABLE_PHY, 0);
    wr8(h, TC_PHY_CTL1, (1600 / 200) << 4 | (1 - 1));     /* auto reset 1600 us, frequency range 1 cycle */
    mod8(h, TC_PHY_CTL2, 0x07, 0);                        /* no automatic PHY resets */
    wr8(h, TC_PHY_BIAS, 0x40);
    wr8(h, TC_PHY_CSQ, 0x0A);
    wr8(h, TC_AVM_CTL, 45);
    mod8(h, TC_HDMI_DET, 0x30, 0);
    mod8(h, TC_HV_RST, 0x30, 0);
    mod8(h, TC_PHY_EN, TC_ENABLE_PHY, TC_ENABLE_PHY);
}

static void set_info_frames(tc358743_handle_t h)
{
    wr8(h, TC_PK_INT_MODE, 0xFF);
    wr8(h, TC_NO_PKT_LIMIT, 0x2C);
    wr8(h, TC_NO_PKT_CLR, 0x53);
    wr8(h, TC_ERR_PK_LIMIT, 0x01);
    wr8(h, TC_NO_PKT_LIMIT2, 0x30);
    wr8(h, TC_NO_GDB_LIMIT, 0x10);
}

/* 8-bit YUV 4:2:2 (UYVY), BT.601 limited range. */
static void set_output_format(tc358743_handle_t h)
{
    mod8(h, TC_VOUT_SET2, TC_SEL422 | TC_VOUT_422FIL_100, TC_SEL422 | TC_VOUT_422FIL_100);
    mod8(h, TC_VI_REP, TC_VOUT_COLOR_SEL_MASK, TC_VOUT_COLOR_601_YCBCR_LIMITED);
    mod16(h, TC_CONFCTL, TC_CONFCTL_YCBCRFMT_MASK, TC_CONFCTL_YCBCRFMT_422_8);
}

static void set_pll(tc358743_handle_t h)
{
    uint32_t prd = h->cfg.refclk_hz / 6000000;                       /* PLL input 6-40 MHz */
    uint32_t fbd = h->cfg.lane_mbps * 1000000ULL / h->cfg.refclk_hz * prd;
    uint32_t hsck = h->cfg.refclk_hz / prd * fbd;
    uint16_t frs = hsck > 500000000 ? 0 : hsck > 250000000 ? 1 : hsck > 125000000 ? 2 : 3;
    sleep_mode(h, true);
    wr16(h, TC_PLLCTL0, (uint16_t)((((prd - 1) << 12) & 0xF000) | ((fbd - 1) & 0x01FF)));
    mod16(h, TC_PLLCTL1, TC_PLLCTL1_FRS_MASK | TC_PLLCTL1_RESETB | TC_PLLCTL1_PLL_EN,
          (uint16_t)(frs << TC_PLLCTL1_FRS_SHIFT) | TC_PLLCTL1_RESETB | TC_PLLCTL1_PLL_EN);
    esp_rom_delay_us(10);
    mod16(h, TC_PLLCTL1, TC_PLLCTL1_CKEN, TC_PLLCTL1_CKEN);
    sleep_mode(h, false);
    ESP_LOGI(TAG, "CSI-2: %u lane(s) at %u Mbit/s (PLL %u/%u)", h->cfg.lanes, (unsigned)(hsck / 1000000), (unsigned)prd,
             (unsigned)fbd);
}

static void set_csi(tc358743_handle_t h)
{
    int lanes = h->cfg.lanes;
    pulse_reset(h, TC_SYSCTL_CTXRST);
    if (lanes < 2) {
        wr32(h, TC_D1W_CNTRL, TC_LANEDISABLE);
    }
    if (lanes < 3) {
        wr32(h, TC_D2W_CNTRL, TC_LANEDISABLE);
    }
    if (lanes < 4) {
        wr32(h, TC_D3W_CNTRL, TC_LANEDISABLE);
    }
    /* D-PHY timing for 594 or 972 Mbit/s per lane (Toshiba REF_02 values) */
    bool fast = h->cfg.lane_mbps > 700;
    wr32(h, TC_LINEINITCNT, fast ? 0x1B58 : 0x0E80);
    wr32(h, TC_LPTXTIMECNT, fast ? 0x007 : 0x003);
    wr32(h, TC_TCLK_HEADERCNT, fast ? 0x2806 : 0x1403);
    wr32(h, TC_TCLK_TRAILCNT, 0x00);
    wr32(h, TC_THS_HEADERCNT, fast ? 0x0806 : 0x0103);
    wr32(h, TC_TWAKEUP, fast ? 0x4268 : 0x4882);
    wr32(h, TC_TCLK_POSTCNT, 0x008);
    wr32(h, TC_THS_TRAILCNT, fast ? 0x5 : 0x2);
    wr32(h, TC_HSTXVREGCNT, 0);
    wr32(h, TC_HSTXVREGEN, (uint32_t)((1u << (lanes + 1)) - 1));    /* clock lane + data lanes */
    wr32(h, TC_TXOPTIONCNTRL, TC_CONTCLKMODE);
    wr32(h, TC_STARTCNTRL, 1);
    wr32(h, TC_CSI_START, 1);
    wr32(h, TC_CSI_CONFW, TC_CONFW_SET | TC_CONFW_CSI_CONTROL | TC_CSI_MODE | TC_TXHSMD |
                              (uint32_t)((lanes - 1) << TC_NOL_SHIFT));
    wr32(h, TC_CSI_CONFW, TC_CONFW_SET | TC_CONFW_ERR_INTENA | TC_TXBRK | TC_QUNK | TC_WCER | TC_INER);
    wr32(h, TC_CSI_CONFW, TC_CONFW_CLEAR | TC_CONFW_ERR_HALT | TC_TXBRK | TC_QUNK);
    wr32(h, TC_CSI_CONFW, TC_CONFW_SET | TC_CONFW_INT_ENA | TC_INTER);
}

static void write_edid(tc358743_handle_t h)
{
    uint8_t edid[256];
    size_t n = tc358743_build_edid(edid, "Sentinel KVM");
    mod8(h, TC_HPD_CTL, TC_HPD_OUT0, 0);        /* no hot-plug while the EDID changes */
    h->hpd = false;
    wr8(h, TC_EDID_LEN1, (uint8_t)n);
    wr8(h, TC_EDID_LEN2, (uint8_t)(n >> 8));
    for (size_t off = 0; off < n; off += 64) {
        uint8_t b[2 + 64];
        uint16_t reg = (uint16_t)(TC_EDID_RAM + off);
        b[0] = (uint8_t)(reg >> 8);
        b[1] = (uint8_t)reg;
        memcpy(b + 2, edid + off, 64);
        i2c_master_transmit(h->dev, b, sizeof(b), 100);
    }
}

/* ------------------------------------------------------------ public */

esp_err_t tc358743_probe(const tc358743_config_t *cfg, tc358743_handle_t *out)
{
    *out = NULL;
    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = cfg->addr ? cfg->addr : TC358743_I2C_ADDR,
                              .scl_speed_hz = 400000};
    struct tc358743 *h = calloc(1, sizeof(*h));
    if (!h) {
        return ESP_ERR_NO_MEM;
    }
    h->cfg = *cfg;
    if (!h->cfg.lanes) {
        h->cfg.lanes = 2;
    }
    if (!h->cfg.lane_mbps) {
        h->cfg.lane_mbps = 972;
    }
    if (!h->cfg.refclk_hz) {
        h->cfg.refclk_hz = 27000000;
    }
    esp_err_t e = i2c_master_bus_add_device(cfg->bus, &dc, &h->dev);
    if (e != ESP_OK) {
        free(h);
        return e;
    }
    uint32_t id = 0;
    e = tc358743_read(h, TC_CHIPID, 2, &id);
    if (e != ESP_OK || (id & 0xFF00) != 0) {
        i2c_master_bus_rm_device(h->dev);
        free(h);
        return e != ESP_OK ? ESP_ERR_NOT_FOUND : ESP_ERR_INVALID_RESPONSE;
    }
    ESP_LOGI(TAG, "TC358743 found at 0x%02x, revision %u", dc.device_address, (unsigned)(id & 0xFF));
    *out = h;
    return ESP_OK;
}

esp_err_t tc358743_init(tc358743_handle_t h)
{
    if (h->cfg.lane_mbps < 62 || h->cfg.lane_mbps > 1000) {
        return ESP_ERR_INVALID_ARG;
    }
    /* IR and CEC stay in reset; restart the CSI transmitter and the HDMI receiver. */
    mod16(h, TC_SYSCTL, TC_SYSCTL_IRRST | TC_SYSCTL_CECRST, TC_SYSCTL_IRRST | TC_SYSCTL_CECRST);
    pulse_reset(h, TC_SYSCTL_CTXRST | TC_SYSCTL_HDMIRST);
    sleep_mode(h, false);
    wr16(h, TC_FIFOCTL, 374);       /* works for 594 and most 972 Mbit/s modes */
    set_ref_clk(h);
    mod8(h, TC_DDC_CTL, TC_DDC5V_MODE_MASK, TC_DDC5V_100MS);
    mod8(h, TC_EDID_MODE, TC_EDID_MODE_MASK, TC_EDID_MODE_E_DDC);
    set_hdmi_phy(h);
    mod8(h, TC_HDCP_MODE, TC_MANUAL_AUTH, TC_MANUAL_AUTH);  /* no HDCP */
    set_info_frames(h);
    mod8(h, TC_VI_MODE, TC_RGB_DVI, 0);
    mod8(h, TC_VOUT_SET2, TC_VOUTCOLORMODE_MASK, TC_VOUTCOLORMODE_AUTO);
    wr8(h, TC_VOUT_SET3, TC_VOUT_EXTCNT);
    set_output_format(h);
    write_edid(h);
    set_pll(h);
    set_csi(h);
    tc358743_stream(h, false);
    ESP_LOGI(TAG, "configured: refclk %u MHz, %u lane(s), %u Mbit/s, UYVY", (unsigned)(h->cfg.refclk_hz / 1000000),
             h->cfg.lanes, (unsigned)h->cfg.lane_mbps);
    return ESP_OK;
}

esp_err_t tc358743_stream(tc358743_handle_t h, bool on)
{
    if (on) {
        /* The receiver must see the clock lane go LP-11 -> HS: non-continuous, then continuous. */
        wr32(h, TC_TXOPTIONCNTRL, 0);
        wr32(h, TC_TXOPTIONCNTRL, TC_CONTCLKMODE);
        wr8(h, TC_VI_MUTE, TC_AUTO_MUTE);
    } else {
        wr8(h, TC_VI_MUTE, TC_AUTO_MUTE | TC_VI_MUTE_BIT);
    }
    mod16(h, TC_CONFCTL, TC_CONFCTL_VBUFEN | TC_CONFCTL_ABUFEN, on ? (TC_CONFCTL_VBUFEN | TC_CONFCTL_ABUFEN) : 0);
    return ESP_OK;
}

esp_err_t tc358743_poll(tc358743_handle_t h, tc358743_signal_t *s)
{
    memset(s, 0, sizeof(*s));
    uint32_t st = 0;
    esp_err_t e = tc358743_read(h, TC_SYS_STATUS, 1, &st);
    if (e != ESP_OK) {
        return e;
    }
    wr8(h, TC_SYS_INT, 0xFF);       /* acknowledge whatever changed; we poll */
    s->ddc5v = st & TC_S_DDC5V;
    s->tmds = st & TC_S_TMDS;
    s->pll_lock = st & TC_S_PHY_PLL;
    s->sync = st & TC_S_SYNC;
    s->hdmi = st & TC_S_HDMI;
    /* Hot-plug follows the source's +5 V, raised 150 ms after it appears (HDMI spec: a
     * source reads the EDID after HPD goes high). */
    int64_t now = esp_timer_get_time();
    if (s->ddc5v && !h->hpd) {
        if (!h->ddc5v_since_us) {
            h->ddc5v_since_us = now;
        } else if (now - h->ddc5v_since_us > 150000) {
            mod8(h, TC_HPD_CTL, TC_HPD_OUT0, TC_HPD_OUT0);
            h->hpd = true;
            ESP_LOGI(TAG, "HDMI source connected: hot-plug raised");
        }
    } else if (!s->ddc5v) {
        h->ddc5v_since_us = 0;
        if (h->hpd) {
            mod8(h, TC_HPD_CTL, TC_HPD_OUT0, 0);
            h->hpd = false;
            ESP_LOGI(TAG, "HDMI source gone");
        }
    }
    if (s->sync && s->hdmi && !h->was_sync) {
        wr8(h, TC_ANA_CTL, TC_APPL_PCSX_NORMAL | TC_ANALOG_ON);    /* reset by DVI mode */
    }
    h->was_sync = s->sync;
    if (!s->sync || !s->tmds) {
        return ESP_OK;
    }
    s->interlaced = rd8(h, TC_VI_STATUS1) & TC_S_V_INTERLACE;
    s->width = (uint16_t)(((rd8(h, TC_DE_WIDTH_H_HI) & 0x1F) << 8) | rd8(h, TC_DE_WIDTH_H_LO));
    s->height = (uint16_t)(((rd8(h, TC_DE_WIDTH_V_HI) & 0x1F) << 8) | rd8(h, TC_DE_WIDTH_V_LO));
    s->frame_w = (uint16_t)(((rd8(h, TC_H_SIZE_HI) & 0x1F) << 8) | rd8(h, TC_H_SIZE_LO));
    s->frame_h = (uint16_t)((((rd8(h, TC_V_SIZE_HI) & 0x3F) << 8) | rd8(h, TC_V_SIZE_LO)) / 2);
    uint32_t fv = (uint32_t)(((rd8(h, TC_FV_CNT_HI) & 0x03) << 8) | rd8(h, TC_FV_CNT_LO));  /* ms x 10 */
    s->fps = fv ? (uint8_t)((10000 + fv / 2) / fv) : 0;
    if (s->interlaced) {
        s->height *= 2;
    }
    return ESP_OK;
}
