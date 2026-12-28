/* Getting an answer from a card that was left in the middle of a write over SPI (sd_wake.c). Plain C, for tests/host. */
#pragma once

typedef struct {
    void (*clk)(int level);
    void (*mosi)(int level);
    void (*cs)(int level);
    int (*miso)(void);
    void (*wait_us)(int us);
} sd_wake_pins_t;

typedef enum {
    SD_WAKE_SILENT,         /* no answer: no card, or one that only a power cut helps */
    SD_WAKE_PLAIN,          /* CMD0 was answered at once, nothing else was sent */
    SD_WAKE_ENDED,          /* CMD0 was answered after the open write was ended */
} sd_wake_t;

sd_wake_t sd_wake(const sd_wake_pins_t *pins);
