# cmake -DNM=... -DELF=... -DMAP=... -P: tab5_camera/cam_fix.c repairs the camera stack through the linker's --wrap. A wrapper that
# nothing calls any more (a new ESP-IDF or esp_video) is dropped from the image without a word, and the repair with it.
execute_process(COMMAND ${NM} ${ELF} OUTPUT_VARIABLE syms RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${NM} ${ELF}: ${rc}")
endif()
foreach(f esp_cam_new_csi_ctlr dw_gdma_channel_register_event_callbacks dw_gdma_del_channel esp_isp_ccm_configure)
    if(NOT syms MATCHES " __wrap_${f}\n")
        message(FATAL_ERROR "tab5_camera/cam_fix.c: nothing calls ${f}() through --wrap, so a repair is out of use")
    endif()
endforeach()
# tab5_board/sd_bus.c: the way out of a stuck SDMMC controller, for the card and for ESP-Hosted.
if(NOT syms MATCHES " __wrap_sdmmc_host_do_transaction\n")
    message(FATAL_ERROR "tab5_board/sd_bus.c: nothing calls sdmmc_host_do_transaction() through --wrap")
endif()
# sapp_core/sapp.c: the app's own reset on the way back to the launcher.
if(NOT syms MATCHES " __wrap_esp_restart_noos\n")
    message(FATAL_ERROR "sapp_core/sapp.c: nothing calls esp_restart_noos() through --wrap, so apps leave the old way")
endif()
# idf_fixes/nvs_page: NVS's page code is the fixed copy and nothing else. Its own check runs only where the step itself does.
file(STRINGS "${MAP}" pages REGEX "libnvs_flash\\.a\\([a-z_]*nvs_page\\.cpp\\.obj\\)")
list(FILTER pages EXCLUDE REGEX "\\(sn_nvs_page\\.cpp\\.obj\\)")
if(NOT syms MATCHES " A sn_nvs_page_fixed\n" OR pages)
    message(FATAL_ERROR "idf_fixes/nvs_page: NVS is not linked with the fixed page code: ${pages}")
endif()
