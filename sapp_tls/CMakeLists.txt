# This Tab5's self-signed TLS certificate, shared by an app's HTTPS servers (see include/sapp_tls.h).
idf_component_register(SRCS "tls_cert.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES sapp_core mbedtls esp_hw_support)
