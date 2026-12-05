# FSK/NRZ bitstream decoders (see include/bitdec.h): POCSAG, with shared bit-cursor, Manchester
# and (later) CRC helpers for TPMS. Plain C with no ESP-IDF includes; tests/host/test_bitdec.c
# builds bitdec.c on a PC.
idf_component_register(SRCS "bitdec.c"
                       INCLUDE_DIRS "include")
