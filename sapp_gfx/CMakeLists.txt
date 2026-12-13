idf_component_register(SRCS "gfx.c" "gfx_cmds.c" "gfx_video.c" "vid_geom.c" "kbd.c" "kbd_nav.c" "theme.c" "return_btn.c" "fullscreen.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lvgl__lvgl
                       PRIV_REQUIRES tab5_board sapp_core esp_timer heap esp_driver_ppa)
