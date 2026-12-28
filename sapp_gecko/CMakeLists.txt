# Updates Silicon Labs EFR32 USB sticks (Zigbee and Thread adapters) through the Gecko Bootloader's
# serial menu (see README.md). Plain C with no ESP-IDF includes: the port, the clock and the file are
# callbacks, so tests/host builds all of it on a PC.
idf_component_register(SRCS "gbl.c" "menu.c" "xmodem.c" "job.c"
                       INCLUDE_DIRS "include")
