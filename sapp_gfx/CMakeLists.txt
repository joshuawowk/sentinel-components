idf_component_register(SRCS "gfx.c" "gfx_cmds.c" "kbd.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lvgl__lvgl
                       PRIV_REQUIRES tab5_board sapp_core esp_timer heap)
