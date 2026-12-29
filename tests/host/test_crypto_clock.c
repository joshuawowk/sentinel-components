/* crypto_clock.c (included): the crystal is selected for the crypto block before ESP-IDF switches the 240 MHz clock off
 * (issue 187). That a reset in between no longer hangs the ROM can only be seen on a Tab5. */
#include <string.h>
#include "t.h"
#include "../../tab5_board/crypto_clock.c"

static char s_steps[128];
void fake_set(const char *reg, const char *field, unsigned v)
{
    CHECK(!strcmp(reg, "HP_SYS_CLKRST_PERI_CLK_CTRL25_REG") && !strcmp(field, "HP_SYS_CLKRST_REG_CRYPTO_CLK_SRC_SEL"));
    strcat(s_steps, v == 0 ? "crystal " : "other ");
}
void __real_esp_clk_tree_initialize(void) { strcat(s_steps, "clock-off "); }

int main(void)
{
    __wrap_esp_clk_tree_initialize();
    CHECK(!strcmp(s_steps, "crystal clock-off "));
    return DONE();
}
