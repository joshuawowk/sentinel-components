/* sapp_gecko's menu reader: every split position, noise in front, result and error text. */
#include <string.h>
#include "gecko_menu.h"
#include "../t.h"

static const char MENU[] = "\x00\xfe noise BL Gecko Boot\r\nGecko Bootloader v1.12.00\r\n1. upload gbl\r\n2. run\r\n"
                           "3. ebl info\r\nBL > ";
static const char GOOD[] = "\r\nbegin upload\r\nCCC\x06\x06\r\nSerial upload complete\r\n";
static const char BAD[] = "\x18\r\nSerial upload aborted\r\nerror 0x4A\r\n\r\nGecko Bootloader v2.04.04\r\nBL > ";

int main(void)
{
    gecko_menu_t m;
    const size_t n = sizeof MENU - 1;
    for (size_t a = 0; a <= n; a++) {
        for (size_t b = a; b <= n; b += 7) {
            gecko_menu_init(&m);
            gecko_menu_feed(&m, (const uint8_t *)MENU, a);
            gecko_menu_feed(&m, (const uint8_t *)MENU + a, b - a);
            gecko_menu_feed(&m, (const uint8_t *)MENU + b, n - b);
            CHECK(m.banner && m.prompt && !strcmp(m.version, "1.12.00") && !m.complete && !m.aborted);
        }
    }
    gecko_menu_init(&m);
    for (size_t i = 0; i < n; i++) {
        CHECK(!m.prompt || i >= n - 1);
        gecko_menu_feed(&m, (const uint8_t *)MENU + i, 1);
    }
    for (size_t a = 0; a < sizeof GOOD; a++) {
        gecko_menu_init(&m);
        gecko_menu_feed(&m, (const uint8_t *)GOOD, a);
        gecko_menu_feed(&m, (const uint8_t *)GOOD + a, sizeof GOOD - 1 - a);
        CHECK(m.complete && !m.aborted);
    }
    for (size_t a = 0; a < sizeof BAD; a++) {
        gecko_menu_init(&m);
        gecko_menu_feed(&m, (const uint8_t *)BAD, a);
        gecko_menu_feed(&m, (const uint8_t *)BAD + a, sizeof BAD - 1 - a);
        CHECK(m.aborted && !m.complete && m.has_error && m.error == 0x4A && !strcmp(m.error_text, "error 0x4A"));
        CHECK(!strcmp(m.version, "2.04.04"));
    }
    gecko_menu_init(&m);
    gecko_menu_feed(&m, (const uint8_t *)"Gecko Bootloader v1.A.3\r\nBL > ", 30);
    CHECK(m.banner && m.prompt && !strcmp(m.version, "1.A.3"));
    gecko_menu_init(&m);                /* no prompt after it, another wording */
    gecko_menu_feed(&m, (const uint8_t *)"Serial upload aborted (code 0x12)", 33);
    gecko_menu_finish(&m);
    CHECK(m.aborted && m.has_error && m.error == 0x12);
    gecko_menu_init(&m);                /* no code at all, and a flood that must stay inside the buffer */
    gecko_menu_feed(&m, (const uint8_t *)"upload aborted ", 15);
    for (int i = 0; i < 1000; i++) {
        gecko_menu_feed(&m, (const uint8_t *)"0y", 2);
    }
    gecko_menu_finish(&m);
    CHECK(m.aborted && !m.has_error && strlen(m.error_text) == sizeof m.error_text - 1);
    return DONE();
}
