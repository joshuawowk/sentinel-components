set(digits "")
if(CONFIG_SAPP_GFX_DIGITS_48)
    set(digits "font_digits_48.c")
endif()
idf_component_register(SRCS "gfx.c" "gfx_lock.c" "gfx_cmds.c" "gfx_video.c" "vid_geom.c" "kbd.c" "kbd_nav.c" "theme.c" "return_btn.c" "fullscreen.c" "private.c" ${digits}
                       INCLUDE_DIRS "include"
                       REQUIRES lvgl__lvgl
                       PRIV_REQUIRES tab5_board sapp_core esp_timer heap esp_driver_ppa)

# kbd.c sees an app hide its on-screen keyboard ("on-screen keyboards the app hides" there). LVGL's own files call
# these functions too, so it is linked against this library.
foreach(f lv_obj_add_flag lv_obj_set_flag)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
endforeach()
idf_component_get_property(lvgl_lib lvgl__lvgl COMPONENT_LIB)
target_link_libraries(${lvgl_lib} INTERFACE ${COMPONENT_LIB})

# A failed LVGL assertion panics (lvgl_assert.h). An app that names a handler header of its own keeps it.
if(CONFIG_LV_ASSERT_HANDLER_INCLUDE STREQUAL "assert.h" OR NOT CONFIG_LV_ASSERT_HANDLER_INCLUDE)
    include(${CMAKE_CURRENT_LIST_DIR}/lvgl_assert.cmake)
    sapp_gfx_lvgl_assert(${lvgl_lib})
else()
    message(WARNING "sapp_gfx: CONFIG_LV_ASSERT_HANDLER_INCLUDE is \"${CONFIG_LV_ASSERT_HANDLER_INCLUDE}\", so a "
                    "failed LVGL assertion does what that header says. If it does not define LV_ASSERT_HANDLER, "
                    "LVGL loops forever and the app freezes. Remove the setting to get a panic and a crash record.")
endif()
