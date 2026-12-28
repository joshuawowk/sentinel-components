/*
 * tab5_board/shutdown.c (included): one of ESP-IDF's five shutdown handlers for all components. The table below behaves
 * as ESP-IDF's esp_system.c (5.4.1 and 6.1): the first free place, the highest place called first.
 */
#include <string.h>
#include "t.h"
#include "../../tab5_board/shutdown.c"

#define PLACES 5
static void (*s_table[PLACES])(void);
static char s_steps[200];

int esp_register_shutdown_handler(void (*fn)(void))
{
    for (int i = 0; i < PLACES; i++) {
        if (s_table[i] == fn) {
            return ESP_ERR_INVALID_STATE;
        }
        if (!s_table[i]) {
            s_table[i] = fn;
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

static int used(void)
{
    int n = 0;
    for (int i = 0; i < PLACES; i++) {
        n += s_table[i] != NULL;
    }
    return n;
}

static void fresh(void)
{
    memset(s_table, 0, sizeof(s_table));
    s_nfns = 0;
    s_registered = false;
}

/* esp_restart()'s handlers; what ran, in order */
static const char *restart(void)
{
    s_steps[0] = 0;
    for (int i = PLACES - 1; i >= 0; i--) {
        if (s_table[i]) {
            s_table[i]();
        }
    }
    return s_steps;
}

#define STEP(name) static void name(void) { strcat(s_steps, #name " "); }
STEP(timekeeping) STEP(wifi) STEP(console) STEP(sound) STEP(sd_wait) STEP(journal) STEP(speaker)
STEP(f1) STEP(f2) STEP(f3) STEP(f4) STEP(f5) STEP(f6)

#define RUNS(want) do { CHECK(!strcmp(restart(), want)); if (strcmp(s_steps, want)) printf("  got: %s\n", s_steps); } while (0)

int main(void)
{
    /* Asset Inventory: sapp_init(), sound, Wi-Fi, and the card last. Ours are newest first, timekeeping is last. */
    fresh();
    esp_register_shutdown_handler(timekeeping);
    CHECK(board_on_restart(console) == ESP_OK && board_on_restart(sound) == ESP_OK);
    CHECK(esp_register_shutdown_handler(wifi) == ESP_OK);
    CHECK(board_on_restart(sd_wait) == ESP_OK);
    CHECK(board_on_restart(sd_wait) == ESP_OK);         /* a second mount */
    CHECK(used() == 3);
    RUNS("wifi sd_wait sound console timekeeping ");

    /* MeshCore Messenger as it is: its own two in ESP-IDF's table. The journal is written before the card is held. */
    fresh();
    esp_register_shutdown_handler(timekeeping);
    board_on_restart(sd_wait);
    esp_register_shutdown_handler(speaker);
    esp_register_shutdown_handler(journal);
    CHECK(esp_register_shutdown_handler(wifi) == ESP_OK && used() == 5);
    RUNS("wifi journal speaker sd_wait timekeeping ");

    /* ... and with its two given to board_on_restart(). */
    fresh();
    esp_register_shutdown_handler(timekeeping);
    board_on_restart(sd_wait);
    board_on_restart(speaker);
    board_on_restart(journal);
    CHECK(esp_register_shutdown_handler(wifi) == ESP_OK && used() == 3);
    RUNS("wifi journal speaker sd_wait timekeeping ");

    /* ESP-IDF's table is full: an error, no abort. Once a place is free the next call brings all of them in. */
    fresh();
    void (*const others[PLACES])(void) = {timekeeping, wifi, f1, f2, f3};
    for (int i = 0; i < PLACES; i++) {
        CHECK(esp_register_shutdown_handler(others[i]) == ESP_OK);
    }
    CHECK(board_on_restart(console) == ESP_ERR_NO_MEM);
    RUNS("f3 f2 f1 wifi timekeeping ");
    s_table[3] = NULL;
    CHECK(board_on_restart(sound) == ESP_OK);
    RUNS("f3 sound console f1 wifi timekeeping ");

    /* Our own list is full: an error, and the eight there still run. */
    fresh();
    void (*const eight[MAX_FNS])(void) = {console, sound, f1, f2, f3, f4, f5, f6};
    for (int i = 0; i < MAX_FNS; i++) {
        CHECK(board_on_restart(eight[i]) == ESP_OK);
    }
    CHECK(board_on_restart(journal) == ESP_ERR_NO_MEM && used() == 1);
    CHECK(board_on_restart(f6) == ESP_OK);
    RUNS("f6 f5 f4 f3 f2 f1 sound console ");
    return DONE();
}
