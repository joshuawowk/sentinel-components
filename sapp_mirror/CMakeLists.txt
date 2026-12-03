# Screen mirror: the app's screen in a browser over HTTPS (see include/sapp_mirror.h).
# mirror_core.c has no ESP-IDF includes; tests/host builds it on a PC.
idf_component_register(SRCS "mirror.c" "mirror_core.c" "mirror_tls.c" "mirror_ui.c"
                       INCLUDE_DIRS "include"
                       EMBED_FILES "page.html"
                       REQUIRES sapp_gfx
                       PRIV_REQUIRES sapp_core sapp_net tab5_board esp_http_server esp_https_server
                                     esp_driver_jpeg esp_mm esp_timer mbedtls)
