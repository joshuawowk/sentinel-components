# WireGuard client for apps (see include/sapp_wg.h). wireguard/ holds the protocol code from
# esphome-libs/wireguard (BSD-3-Clause) and trombik/esp_wireguard's X25519 (MIT); see
# wireguard/PROVENANCE.md. wg_core.c has no ESP-IDF includes; tests/host builds it on a PC.
set(WG wireguard)
idf_component_register(SRCS "wg.c" "wg_core.c" "wg_ui.c"
                            "${WG}/crypto.c" "${WG}/wireguard.c" "${WG}/wireguardif.c" "${WG}/wireguard-platform.c"
                            "${WG}/crypto/refc/blake2s.c" "${WG}/crypto/refc/chacha20.c"
                            "${WG}/crypto/refc/chacha20poly1305.c" "${WG}/crypto/refc/poly1305-donna.c"
                            "${WG}/crypto/refc/x25519.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "." "${WG}"
                       REQUIRES sapp_gfx
                       PRIV_REQUIRES sapp_core sapp_net lwip esp_netif esp_timer mbedtls)

# The peer's allowed IPs (wg_core.h WGC_ROUTES_MAX). Every file that includes wireguard.h must
# see the same value: it sizes struct wireguard_peer.
target_compile_definitions(${COMPONENT_LIB} PRIVATE CONFIG_WIREGUARD_MAX_SRC_IPS=8)
# The upstream sources ignore mbedtls_ctr_drbg_random()'s result in places.
set_source_files_properties("${WG}/wireguard-platform.c" "${WG}/wireguard.c" "${WG}/wireguardif.c"
                            PROPERTIES COMPILE_OPTIONS "-Wno-unused-result")
# x25519.c passes the one-limb constant a24 where a full field element is declared, with its
# length (mul(..., a24, 1)); GCC 12 and later warn that it might read 32 bytes.
set_source_files_properties("${WG}/crypto/refc/x25519.c" PROPERTIES COMPILE_OPTIONS "-Wno-stringop-overread")

# Routes: wg.c wraps ESP-IDF's lwIP routing hook (ip4_route_src_hook, see wg.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ip4_route_src_hook"
                                                 "-Wl,-u,__wrap_ip4_route_src_hook")
