/*
 * Random numbers for keys and passwords (sapp_random(), sapp_auth.h).
 *
 * The ESP32-P4 has no radio, whose noise feeds the random number generator of other chips. ESP-IDF vouches for esp_random() here only
 * while SAR ADC 1 samples noise for it (bootloader_random_enable()), and the bootloader switches that off before it starts the app. The
 * ADC cannot stay on, nor be switched on for each key: enabling resets the ADC under an app that measures with it. So it runs once, for
 * some 12 ms at the start of the app (sapp_init(), before the app had a chance to set the ADC up), to seed a generator from which
 * everything else comes.
 *
 * Whether the seeding worked cannot be noticed: bootloader_random_enable() and esp_fill_random() return nothing, and bytes from a source that
 * stayed off look just as random. So there is no check here that would only pretend to know.
 */
#include "sdkconfig.h"
#include "bootloader_random.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sapp_auth.h"
#include "sn_drbg.h"
#include "sn_webauth.h"

#define NOISE_MS 10             /* the ADC takes some 25 samples in a ms, each stirred into the generator's state */

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 5, 2) && CONFIG_IDF_TARGET_ESP32P4
#include "soc/adc_reg.h"
#include "esp_private/regi2c_ctrl.h"
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/lp_adc_reg.h"
#include "soc/pmu_reg.h"
#include "soc/regi2c_saradc.h"
#include "soc/soc.h"
/* bootloader_random_disable() does nothing there yet (up to 5.5.1): the ADC would go on for the generator, and what the app then measures is
 * wrong (5.4.1, an open pin: 1107, before 2214). So what bootloader_random_enable() changes is put back here. */
static const uint32_t NOISE_REGS[] = {ADC_CTRL2_REG, ADC_CTRL_REG_REG, ADC_SAR1_PATT_TAB1_REG, RTCADC_MEAS1_MUX_REG};
#define N_NOISE_REGS (sizeof(NOISE_REGS) / sizeof(NOISE_REGS[0]))
#endif

static SemaphoreHandle_t s_mtx;
static StaticSemaphore_t s_mtx_buf;
static portMUX_TYPE s_init_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_seeded;           /* everything below: under s_mtx */
static sn_drbg_t s_gen;

static void lock(void)
{
    portENTER_CRITICAL(&s_init_mux);
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateMutexStatic(&s_mtx_buf);
    }
    portEXIT_CRITICAL(&s_init_mux);
    xSemaphoreTake(s_mtx, portMAX_DELAY);
}

static void seed_locked(void)
{
    if (s_seeded) {
        return;
    }
    uint8_t seed[64];           /* 512 bits read for the 256 that count */
    int64_t t0 = esp_timer_get_time();
#ifdef N_NOISE_REGS
    uint32_t was[N_NOISE_REGS];             /* readable only with the ADC's clocks on, which bootloader_random_enable() leaves on too */
    SET_PERI_REG_MASK(HP_SYS_CLKRST_SOC_CLK_CTRL2_REG, HP_SYS_CLKRST_REG_ADC_APB_CLK_EN);
    SET_PERI_REG_MASK(HP_SYS_CLKRST_PERI_CLK_CTRL23_REG, HP_SYS_CLKRST_REG_ADC_CLK_EN);
    for (size_t i = 0; i < N_NOISE_REGS; i++) {
        was[i] = REG_READ(NOISE_REGS[i]);
    }
    regi2c_saradc_enable();                 /* its analog part, over the chip's internal I2C */
    uint8_t msb = REGI2C_READ_MASK(I2C_SAR_ADC, I2C_SAR_ADC_SAR1_INIT_CODE_MSB), lsb = REGI2C_READ_MASK(I2C_SAR_ADC, I2C_SAR_ADC_SAR1_INIT_CODE_LSB);
    uint8_t ent = REGI2C_READ_MASK(I2C_SAR_ADC, I2C_SAR_ADC_ENT_VDD_GRP1), dtest = REGI2C_READ_MASK(I2C_SAR_ADC, I2C_SAR_ADC_DTEST_VDD_GRP1);
#endif
    bootloader_random_enable();
    vTaskDelay(pdMS_TO_TICKS(NOISE_MS) + 1);
    esp_fill_random(seed, sizeof(seed));
    bootloader_random_disable();
#ifdef N_NOISE_REGS
    for (size_t i = 0; i < N_NOISE_REGS; i++) {
        REG_WRITE(NOISE_REGS[i], was[i]);
    }
    REGI2C_WRITE_MASK(I2C_SAR_ADC, I2C_SAR_ADC_SAR1_INIT_CODE_MSB, msb);
    REGI2C_WRITE_MASK(I2C_SAR_ADC, I2C_SAR_ADC_SAR1_INIT_CODE_LSB, lsb);
    REGI2C_WRITE_MASK(I2C_SAR_ADC, I2C_SAR_ADC_ENT_VDD_GRP1, ent);
    REGI2C_WRITE_MASK(I2C_SAR_ADC, I2C_SAR_ADC_DTEST_VDD_GRP1, dtest);
    regi2c_saradc_disable();
#endif
    sn_drbg_init(&s_gen, seed, sizeof(seed));
    sn_wa_wipe(seed, sizeof(seed));
    s_seeded = true;
    ESP_LOGI("random", "seeded in %d us", (int)(esp_timer_get_time() - t0));
}

void sapp_random_init(void)
{
    lock();
    seed_locked();
    xSemaphoreGive(s_mtx);
}

void sapp_random(void *out, size_t len)
{
    uint8_t now[32];
    esp_fill_random(now, sizeof(now));
    lock();
    seed_locked();              /* before sapp_init(), or in an app without it */
    sn_drbg_fill(&s_gen, out, len, now, sizeof(now));
    xSemaphoreGive(s_mtx);
}
