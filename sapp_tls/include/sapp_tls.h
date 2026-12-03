/*
 * This Tab5's TLS certificate, for the pages and streams an app serves over the network.
 * ECDSA P-256, self-signed, made on the Tab5 the first time it is needed and kept in the
 * app's settings ("tls_cert", and "tls_key" as a secret). A browser warns about a
 * self-signed certificate; the fingerprint shown on the Tab5 lets the user check it.
 *
 * Builds with mbedTLS 3.6 (ESP-IDF 5.4) and 4.x (ESP-IDF 6.x; there sdkconfig needs
 * CONFIG_MBEDTLS_X509_CREATE_C=y and CONFIG_MBEDTLS_X509_CRT_WRITE_C=y).
 *
 * One certificate for all of an app's HTTPS servers (the screen mirror, Sentinel Files' web
 * file manager). Any task.
 */
#pragma once
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* PEM texts, NUL-terminated; the lengths include the NUL (as esp_https_server wants them).
 * They stay valid after tls_cert_reset(), so a running server keeps working; restart it to
 * serve the new certificate. Making a new key takes about a second. */
esp_err_t tls_cert_get(const char **cert_pem, size_t *cert_len, const char **key_pem, size_t *key_len);
/* SHA-256 of the certificate as "AB:CD:...", 95 characters and a NUL; "" if there is none yet. */
void tls_cert_fingerprint(char out[96]);
/* Forget the certificate and key; the next tls_cert_get() makes new ones. */
esp_err_t tls_cert_reset(void);

#ifdef __cplusplus
}
#endif
