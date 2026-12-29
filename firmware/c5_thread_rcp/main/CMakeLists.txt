# esp_ot_rcp.c, esp_ot_config.h and Kconfig.projbuild are copied unchanged from ESP-IDF v6.1
# (examples/openthread/ot_rcp/main, commit fff9895c82d7). This file is Sentinel's: it names the
# components the code uses itself, in place of the example's idf_component.yml, which pulls in
# the example console components (iperf, coexist-cmd, ...) that this image does not use.
idf_component_register(SRCS "esp_ot_rcp.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES openthread nvs_flash esp_event vfs)
