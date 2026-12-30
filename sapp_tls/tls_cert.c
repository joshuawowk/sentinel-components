#include "sapp_tls.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/version.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#if MBEDTLS_VERSION_MAJOR >= 4
#include "psa/crypto.h"
#else
#include "mbedtls/ecp.h"
#include "mbedtls/sha256.h"
#endif
#include "sapp_auth.h"
#include "sapp_settings.h"

static const char *TAG = "tls_cert";
#define PEM_MAX 1200

static char *s_cert, *s_key;            /* PEM, NUL-terminated */

/* Several tasks ask (each server as it starts, settings pages for the fingerprint). */
static SemaphoreHandle_t s_mtx;
static StaticSemaphore_t s_mtx_buf;
static portMUX_TYPE s_init_mux = portMUX_INITIALIZER_UNLOCKED;

static void lock(void)
{
    if (!s_mtx) {
        taskENTER_CRITICAL(&s_init_mux);
        if (!s_mtx) {
            s_mtx = xSemaphoreCreateMutexStatic(&s_mtx_buf);
        }
        taskEXIT_CRITICAL(&s_init_mux);
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_mtx);
}

#if MBEDTLS_VERSION_MAJOR < 4
static int rng(void *ctx, unsigned char *buf, size_t len)
{
    (void)ctx;
    sapp_random(buf, len);
    return 0;
}
#endif

static int make_key(mbedtls_pk_context *pk)
{
#if MBEDTLS_VERSION_MAJOR >= 4
    if (psa_crypto_init() != PSA_SUCCESS) {
        return -1;
    }
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    /* Not psa_generate_key(): ESP-IDF's PSA takes its random numbers straight from esp_fill_random(). Any 32 bytes are a key, except
     * zero and the few (1 in 2^32) from the curve's order on, which the import refuses: then others. */
    mbedtls_svc_key_id_t id;
    psa_status_t st = PSA_ERROR_INVALID_ARGUMENT;
    for (int i = 0; i < 4 && st == PSA_ERROR_INVALID_ARGUMENT; i++) {
        uint8_t d[32];
        sapp_random(d, sizeof(d));
        st = psa_import_key(&a, d, sizeof(d), &id);
        mbedtls_platform_zeroize(d, sizeof(d));
    }
    if (st != PSA_SUCCESS) {
        return -1;
    }
    int r = mbedtls_pk_copy_from_psa(id, pk);
    psa_destroy_key(id);
    return r;
#else
    int r = mbedtls_pk_setup(pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    return r ? r : mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(*pk), rng, NULL);
#endif
}

/* A new key and certificate into s_key / s_cert (PSRAM). */
static esp_err_t make_cert(void)
{
    mbedtls_pk_context pk;
    mbedtls_x509write_cert crt;
    mbedtls_pk_init(&pk);
    mbedtls_x509write_crt_init(&crt);
    char *cert = heap_caps_calloc(1, PEM_MAX, MALLOC_CAP_SPIRAM);
    char *key = heap_caps_calloc(1, PEM_MAX, MALLOC_CAP_SPIRAM);
    int r = cert && key ? make_key(&pk) : -1;
    if (r == 0) {
        uint8_t mac[6] = {0};
        esp_read_mac(mac, ESP_MAC_BASE);
        char name[96];
        snprintf(name, sizeof(name), "CN=Sentinel Tab5 %02X%02X%02X,O=Sentinel", mac[3], mac[4], mac[5]);
        unsigned char serial[16];
        sapp_random(serial, sizeof(serial));
        serial[0] &= 0x7f;              /* a positive number */
        serial[0] |= 0x01;              /* and not starting with a zero byte */
        mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&crt, &pk);
        mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
        r = mbedtls_x509write_crt_set_subject_name(&crt, name);
        r = r ? r : mbedtls_x509write_crt_set_issuer_name(&crt, name);
        r = r ? r : mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial));
        /* Fixed dates: the Tab5's clock may not be set when the certificate is made. */
        r = r ? r : mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20491231235959");
        r = r ? r : mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
    }
    if (r == 0) {
#if MBEDTLS_VERSION_MAJOR >= 4
        r = mbedtls_x509write_crt_pem(&crt, (unsigned char *)cert, PEM_MAX);
#else
        r = mbedtls_x509write_crt_pem(&crt, (unsigned char *)cert, PEM_MAX, rng, NULL);
#endif
    }
    if (r == 0) {
        r = mbedtls_pk_write_key_pem(&pk, (unsigned char *)key, PEM_MAX);
    }
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    if (r != 0) {
        ESP_LOGE(TAG, "could not make a certificate (-0x%04x)", (unsigned)-r);
        free(cert);
        free(key);
        return ESP_FAIL;
    }
    if (cfg_set_str("tls_cert", cert) != ESP_OK || cfg_set_str("tls_key", key) != ESP_OK) {
        ESP_LOGW(TAG, "certificate made but not saved: a new one comes at the next start");
    }
    s_cert = cert;
    s_key = key;
    ESP_LOGI(TAG, "made a new certificate");
    return ESP_OK;
}

static bool load(void)
{
    char *cert = heap_caps_calloc(1, PEM_MAX, MALLOC_CAP_SPIRAM);
    char *key = heap_caps_calloc(1, PEM_MAX, MALLOC_CAP_SPIRAM);
    if (cert && key && cfg_get_str("tls_cert", cert, PEM_MAX) && cfg_get_str("tls_key", key, PEM_MAX) &&
        strstr(cert, "-----BEGIN CERTIFICATE-----") && strstr(key, "PRIVATE KEY-----")) {
        s_cert = cert;
        s_key = key;
        return true;
    }
    free(cert);
    free(key);
    return false;
}

esp_err_t tls_cert_get(const char **cert_pem, size_t *cert_len, const char **key_pem, size_t *key_len)
{
    lock();
    if (!s_cert && !load()) {
        esp_err_t e = make_cert();
        if (e != ESP_OK) {
            unlock();
            return e;
        }
    }
    *cert_pem = s_cert;
    *cert_len = strlen(s_cert) + 1;
    *key_pem = s_key;
    *key_len = strlen(s_key) + 1;
    unlock();
    return ESP_OK;
}

void tls_cert_fingerprint(char out[96])
{
    out[0] = 0;
    lock();
    if (!s_cert && !load()) {
        unlock();
        return;
    }
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    if (mbedtls_x509_crt_parse(&crt, (const unsigned char *)s_cert, strlen(s_cert) + 1) == 0) {
        uint8_t h[32];
        bool ok;
#if MBEDTLS_VERSION_MAJOR >= 4
        size_t hl = 0;
        ok = psa_crypto_init() == PSA_SUCCESS &&
             psa_hash_compute(PSA_ALG_SHA_256, crt.raw.p, crt.raw.len, h, sizeof(h), &hl) == PSA_SUCCESS;
#else
        ok = mbedtls_sha256(crt.raw.p, crt.raw.len, h, 0) == 0;
#endif
        for (int i = 0; ok && i < 32; i++) {
            snprintf(out + i * 3, 4, i < 31 ? "%02X:" : "%02X", h[i]);
        }
    }
    mbedtls_x509_crt_free(&crt);
    unlock();
}

esp_err_t tls_cert_reset(void)
{
    lock();
    /* Not freed: a server started with these texts keeps pointers into them until it stops
     * (esp_https_server parses them for every new connection). A reset is rare and by hand;
     * the two buffers are 2.4 KB. */
    s_cert = s_key = NULL;
    cfg_erase("tls_cert");
    cfg_erase("tls_key");
    unlock();
    return ESP_OK;
}
