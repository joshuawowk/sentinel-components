# Decoders for 433/315 MHz on-off-keyed sensors and remotes (see include/rfdec.h). Plain C with no
# ESP-IDF includes; tests/host/test_rfdec.c builds rfdec.c on a PC.
idf_component_register(SRCS "rfdec.c"
                       INCLUDE_DIRS "include")
