# Web control while an app runs (include/sapp_remote.h): the launcher's sign-in, page and API on
# the app's own HTTPS server. json_flat.c, body_read.c and ../sapp_core/shared/sn_webauth.c, sn_remote.c are
# plain C; tests/host builds them on a PC.
idf_component_register(SRCS "remote.c" "json_flat.c" "remote_feed.c" "remote_badge.c" "remote_panel.c" "remote_ask.c" "leave_wait.c" "body_read.c" "../sapp_core/shared/sn_webauth.c" "../sapp_core/shared/sn_remote.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "." "../sapp_core/shared"
                       REQUIRES esp_http_server sapp_gfx
                       PRIV_REQUIRES sapp_core esp_https_server esp_partition esp_timer esp_netif
                                     esp_app_format esp_hw_support heap lwip)

# The page (page/, the same files as the launcher's), gzipped at build time and embedded: the
# server sends it as it is, with Content-Encoding: gzip. The names carry remote_ so they do not
# clash with another component's embedded index.html. mtime=0 keeps the build reproducible.
idf_build_get_property(sr_python PYTHON)
foreach(_f index.html app.js app.css)
    set(_gz "${CMAKE_CURRENT_BINARY_DIR}/remote_${_f}.gz")
    add_custom_command(OUTPUT "${_gz}"
        COMMAND "${sr_python}" -c "import gzip,sys; d=open(sys.argv[1],'rb').read(); open(sys.argv[2],'wb').write(gzip.compress(d,9,mtime=0))"
                "${CMAKE_CURRENT_LIST_DIR}/page/${_f}" "${_gz}"
        DEPENDS "${CMAKE_CURRENT_LIST_DIR}/page/${_f}"
        VERBATIM)
    target_add_binary_data(${COMPONENT_LIB} "${_gz}" BINARY)
endforeach()
