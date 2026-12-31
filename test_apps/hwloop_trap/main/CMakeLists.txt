idf_component_register(SRCS "main.c" "loops.S" PRIV_REQUIRES esp_driver_gptimer spi_flash vfs)
# In the build unless -D FIX=0 (the project's CMakeLists.txt).
idf_component_optional_requires(PRIVATE sapp_core)
