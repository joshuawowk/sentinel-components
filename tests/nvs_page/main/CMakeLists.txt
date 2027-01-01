idf_component_register(SRCS "main.c" INCLUDE_DIRS "." PRIV_REQUIRES nvs_flash esp_partition log)
target_link_options(${COMPONENT_LIB} INTERFACE -Wl,--wrap=esp_partition_write -Wl,--wrap=esp_partition_write_raw
                    -Wl,--wrap=esp_partition_erase_range -Wl,--wrap=esp_partition_find_first)
