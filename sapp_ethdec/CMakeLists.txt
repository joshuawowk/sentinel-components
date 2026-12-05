# Ethernet frame decoders, link statistics and PCAP files (see include/ethdec.h). Plain C with no
# ESP-IDF includes; tests/host/test_ethdec.c builds these sources on a PC.
idf_component_register(SRCS "ethd_frame.c" "ethd_l2.c" "ethd_l3.c" "ethd_text.c" "ethd_stats.c"
                            "ethd_pcap.c"
                       INCLUDE_DIRS "include")
