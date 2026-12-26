# sapp_gfx_lvgl_assert(<lvgl target>): a failed LVGL assertion panics instead of looping forever (lvgl_assert.h).
# Called on the managed lvgl component by CMakeLists.txt, and on the PC's LVGL by tests/host.
#
# A definition on LVGL's own target, because LVGL takes one over its Kconfig value, and so no app has to change its
# sdkconfig. PUBLIC: files that include LVGL's private headers see the same handler.
set(SAPP_GFX_LVGL_ASSERT_H ${CMAKE_CURRENT_LIST_DIR}/lvgl_assert.h)
function(sapp_gfx_lvgl_assert target)
    target_compile_definitions(${target} PUBLIC "LV_ASSERT_HANDLER_INCLUDE=\"${SAPP_GFX_LVGL_ASSERT_H}\"")
endfunction()
